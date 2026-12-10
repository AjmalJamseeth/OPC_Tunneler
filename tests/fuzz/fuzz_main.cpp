// spancom-fuzz (WP-1.8; NFR-004, TC-114): feeds mutated input to every decoder
// that reads data from a peer or a file, and checks for crashes, hangs and
// memory growth. Test tool only.
//
//   spancom-fuzz --target all|frames|messages|values|decompress|json|config|pairing
//                [--seconds N] [--slice N] [--seed N] [--out DIR]
//
// Exit code 0 when no finding was made.
#include <windows.h>
#include <crtdbg.h>
#include <psapi.h>

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "codec/compress.h"
#include "codec/frame.h"
#include "codec/messages.h"
#include "codec/session.h"
#include "codec/value.h"
#include "codec/wire.h"
#include "core/config.h"
#include "core/json.h"
#include "core/log.h"
#include "crash_trace.h"
#include "security/pairing.h"

#if defined(SPANCOM_ASAN)
#include <sanitizer/asan_interface.h>
#endif

namespace codec = spancom::codec;

namespace {

// ------------------------------------------------------------------ state

std::string g_out_dir = ".";
const char* g_target = "";
std::string g_input;                      // the input being processed
std::atomic<std::uint64_t> g_call_start;  // ms; 0 when not in a call

void save_input(const char* kind) {
    char name[MAX_PATH];
    std::snprintf(name, sizeof name, "%s\\fuzz-%s-%s-%lu.bin", g_out_dir.c_str(), kind, g_target,
                  GetCurrentProcessId());
    FILE* f = nullptr;
    if (fopen_s(&f, name, "wb") == 0 && f != nullptr) {
        fwrite(g_input.data(), 1, g_input.size(), f);
        fclose(f);
        std::printf("    input saved to %s (%u bytes)\n", name,
                    static_cast<unsigned>(g_input.size()));
    }
}

LONG WINAPI on_crash(EXCEPTION_POINTERS* info) {
    std::printf("\n*** FINDING: crash in target %s\n", g_target);
    save_input("crash");
    return spancom::test::print_crash(info);
}

#if defined(SPANCOM_ASAN)
void on_asan_death() {
    std::printf("\n*** FINDING: AddressSanitizer error in target %s\n", g_target);
    save_input("asan");
}
#endif

std::uint64_t now_ms() { return GetTickCount64(); }

// Memory growth allowed after warm-up. The AddressSanitizer build keeps
// freed memory in a quarantine (4 MiB under the test settings) and caches in
// its allocator, so it gets more room; a real leak over a long run grows far
// beyond either limit.
#if defined(SPANCOM_ASAN)
const long long kGrowthLimitKib = 16 * 1024;
#else
const long long kGrowthLimitKib = 4 * 1024;
#endif

std::size_t memory_bytes() {
    PROCESS_MEMORY_COUNTERS pmc = {};
    pmc.cb = sizeof pmc;
    GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc);
    return pmc.PagefileUsage;
}

// ---------------------------------------------------------------- seeds

std::string frames_of(std::uint16_t type, std::uint32_t channel, const std::string& payload,
                      std::uint32_t* seq, std::size_t max_payload, bool compress) {
    std::string out;
    for (const std::string& f :
         codec::encode_message(type, channel, payload, seq, max_payload, compress)) {
        out += f;
    }
    return out;
}

std::string hello_payload() {
    codec::Hello h;
    h.versions = {1, 2};
    h.node_id = "node";
    h.build = "build";
    h.capabilities = 1;
    h.clock_utc = 123456789;
    return codec::encode(h);
}

codec::Value sample_value(int kind) {
    codec::Value v;
    switch (kind % 6) {
    case 0:
        v.vt = codec::kVtI4;
        v.bits = 0xFFFFFFFFu;
        break;
    case 1:
        v.vt = codec::kVtBstr;
        v.str = L"Temp °C";
        break;
    case 2:
        v.vt = codec::kVtDecimal;
        v.dec.scale = 4;
        v.dec.hi32 = 7;
        break;
    case 3: {
        v.vt = codec::kVtArray | codec::kVtR8;
        v.array = std::make_shared<codec::ArrayData>();
        v.array->element_vt = codec::kVtR8;
        v.array->bounds.push_back(codec::ArrayBound{3, -1});
        v.array->fixed.assign(24, 0x40);
        break;
    }
    case 4: {
        v.vt = codec::kVtArray | codec::kVtBstr;
        v.array = std::make_shared<codec::ArrayData>();
        v.array->element_vt = codec::kVtBstr;
        v.array->bounds.push_back(codec::ArrayBound{2, 0});
        v.array->strings = {L"a", L""};
        v.array->string_null = {0, 1};
        break;
    }
    default: {
        v.vt = codec::kVtArray | codec::kVtVariant;
        v.array = std::make_shared<codec::ArrayData>();
        v.array->element_vt = codec::kVtVariant;
        v.array->bounds.push_back(codec::ArrayBound{2, 0});
        v.array->variants.push_back(sample_value(0));
        v.array->variants.push_back(sample_value(1));
        break;
    }
    }
    return v;
}

std::vector<std::string> seeds_frames() {
    std::vector<std::string> s;
    std::uint32_t seq = 0;
    s.push_back(frames_of(codec::msg::kHello, 0, hello_payload(), &seq, 1024 * 1024, false));
    seq = 0;
    std::string big;
    for (int i = 0; i < 300; ++i) {
        big += "value " + std::to_string(i % 10) + ";";
    }
    s.push_back(frames_of(codec::msg::kDataChange, 3, big, &seq, 256, true));
    seq = 0;
    s.push_back(frames_of(codec::msg::kKeepalive, 0, std::string(8, '\x11'), &seq, 1024, false) +
                frames_of(codec::msg::kCredit, 5, std::string("\x00\x00\x01\x00", 4), &seq, 1024,
                          false));
    seq = 0;
    s.push_back(frames_of(codec::msg::kWrite, 7, std::string(40, 'w'), &seq, 16, false));
    return s;
}

void run_frames(const std::string& in) {
    codec::FrameDecoder d;
    d.set_compression_allowed(true);
    std::vector<codec::Message> out;
    std::size_t pos = 0;
    std::size_t step = 1;
    while (pos < in.size()) {
        step = 1 + (static_cast<unsigned char>(in[pos]) % 97);
        const std::size_t n = in.size() - pos < step ? in.size() - pos : step;
        if (!d.feed(in.data() + pos, n, &out)) {
            break;
        }
        pos += n;
    }
}

std::vector<std::string> seeds_messages() {
    std::vector<std::string> s;
    s.push_back(std::string(1, '\0') + hello_payload());
    codec::HelloAck a;
    a.version = 1;
    s.push_back(std::string(1, '\1') + codec::encode(a));
    codec::Keepalive k;
    k.token = 77;
    s.push_back(std::string(1, '\2') + codec::encode(k));
    codec::Credit c;
    c.bytes = 4096;
    s.push_back(std::string(1, '\3') + codec::encode(c));
    codec::ErrorMessage e;
    e.code = 0xA0A50009u;
    e.check = "limit.string";
    e.text = "too long";
    s.push_back(std::string(1, '\4') + codec::encode(e));
    codec::Close cl;
    cl.text = "bye";
    s.push_back(std::string(1, '\5') + codec::encode(cl));
    codec::Enrol en;
    en.token = std::string(32, 't');
    en.node_id = "n";
    s.push_back(std::string(1, '\6') + codec::encode(en));
    codec::EnrolAck ea;
    ea.text = "ok";
    s.push_back(std::string(1, '\7') + codec::encode(ea));
    return s;
}

void run_messages(const std::string& in) {
    if (in.empty()) {
        return;
    }
    const std::string p = in.substr(1);
    codec::CodecError e;
    switch (static_cast<unsigned char>(in[0]) % 8) {
    case 0: { codec::Hello m; codec::decode(p, &m, &e); break; }
    case 1: { codec::HelloAck m; codec::decode(p, &m, &e); break; }
    case 2: { codec::Keepalive m; codec::decode(p, &m, &e); break; }
    case 3: { codec::Credit m; codec::decode(p, &m, &e); break; }
    case 4: { codec::ErrorMessage m; codec::decode(p, &m, &e); break; }
    case 5: { codec::Close m; codec::decode(p, &m, &e); break; }
    case 6: { codec::Enrol m; codec::decode(p, &m, &e); break; }
    default: { codec::EnrolAck m; codec::decode(p, &m, &e); break; }
    }
}

// Session messages (WP-2.1): a tag byte chooses the type.
template <typename T>
void add_seed(std::vector<std::string>* s, unsigned tag, const T& m) {
    s->push_back(std::string(1, static_cast<char>(tag)) + codec::encode(m));
}

std::vector<std::string> seeds_session() {
    std::vector<std::string> s;
    codec::Open o;
    o.exposure = L"Plant.Server";
    add_seed(&s, 0, o);
    codec::OpenAck oa;
    oa.status.vendor_info = L"v";
    add_seed(&s, 1, oa);
    add_seed(&s, 2, codec::CloseSession());
    add_seed(&s, 3, codec::StatusResult());
    add_seed(&s, 4, codec::ShutdownNotice());
    codec::AddGroup ag;
    ag.name = L"g";
    add_seed(&s, 5, ag);
    add_seed(&s, 6, codec::AddGroupResult());
    add_seed(&s, 7, codec::SetGroupState());
    add_seed(&s, 8, codec::SetGroupStateResult());
    add_seed(&s, 9, codec::RemoveGroup());
    add_seed(&s, 10, codec::ResultOnly());
    codec::AddItems ai;
    codec::ItemDef d;
    d.item_id = L"A.B";
    d.blob = "bb";
    ai.items.push_back(d);
    ai.items.push_back(d);
    add_seed(&s, 11, ai);
    codec::AddItemsResult air;
    air.items.resize(2);
    add_seed(&s, 12, air);
    codec::ItemHandles ih;
    ih.handles = {1, 2, 3};
    add_seed(&s, 13, ih);
    codec::SetDatatypes sd;
    sd.handles = {1, 2};
    sd.types = {3, 5};
    add_seed(&s, 14, sd);
    codec::ItemErrors ie;
    ie.errors = {0, 1};
    add_seed(&s, 15, ie);
    codec::Read rd;
    rd.handles = {1};
    add_seed(&s, 16, rd);
    codec::ReadResult rr;
    rr.items.resize(1);
    rr.items[0].value = sample_value(1);
    add_seed(&s, 17, rr);
    codec::Write wr;
    wr.handles = {1, 2};
    wr.values = {sample_value(0), sample_value(2)};
    add_seed(&s, 18, wr);
    codec::AsyncRead ar;
    ar.handles = {4};
    add_seed(&s, 19, ar);
    codec::AsyncWrite aw;
    aw.handles = {4};
    aw.values = {sample_value(3)};
    add_seed(&s, 20, aw);
    add_seed(&s, 21, codec::Refresh());
    add_seed(&s, 22, codec::Cancel());
    codec::ItemValues iv;
    iv.items.resize(2);
    iv.items[1].value = sample_value(4);
    add_seed(&s, 23, iv);
    codec::WriteComplete wc;
    wc.clients = {1};
    wc.errors = {0};
    add_seed(&s, 24, wc);
    add_seed(&s, 25, codec::CancelComplete());
    codec::Browse b;
    b.op = codec::kBrowseItemIds;
    b.text = L"*";
    add_seed(&s, 26, b);
    codec::BrowseResult br;
    br.strings = {L"a", L"b"};
    add_seed(&s, 27, br);
    codec::GetProperties gp;
    gp.op = codec::kPropertiesGet;
    gp.ids = {1, 2};
    add_seed(&s, 28, gp);
    codec::Properties pr;
    pr.items.resize(2);
    pr.items[0].value = sample_value(2);
    add_seed(&s, 29, pr);
    codec::ValidateItems vi;
    vi.items.items.resize(1);
    add_seed(&s, 30, vi);
    add_seed(&s, 31, codec::ItemAttributesRequest());
    codec::ItemAttributesResult iar;
    iar.items.resize(2);
    iar.items[0].eu_info = sample_value(1);
    add_seed(&s, 32, iar);
    return s;
}

template <typename T>
void decode_as(const std::string& p) {
    T m;
    codec::CodecError e;
    if (codec::decode(p, &m, &e)) {
        // A message that decodes must encode to the same bytes.
        if (codec::encode(m) != p) {
            std::printf("FINDING: session message re-encodes differently\n");
            std::fflush(stdout);
            std::abort();
        }
    }
}

void run_session(const std::string& in) {
    if (in.empty()) {
        return;
    }
    const std::string p = in.substr(1);
    switch (static_cast<unsigned char>(in[0]) % 33) {
    case 0: decode_as<codec::Open>(p); break;
    case 1: decode_as<codec::OpenAck>(p); break;
    case 2: decode_as<codec::CloseSession>(p); break;
    case 3: decode_as<codec::StatusResult>(p); break;
    case 4: decode_as<codec::ShutdownNotice>(p); break;
    case 5: decode_as<codec::AddGroup>(p); break;
    case 6: decode_as<codec::AddGroupResult>(p); break;
    case 7: decode_as<codec::SetGroupState>(p); break;
    case 8: decode_as<codec::SetGroupStateResult>(p); break;
    case 9: decode_as<codec::RemoveGroup>(p); break;
    case 10: decode_as<codec::ResultOnly>(p); break;
    case 11: decode_as<codec::AddItems>(p); break;
    case 12: decode_as<codec::AddItemsResult>(p); break;
    case 13: decode_as<codec::ItemHandles>(p); break;
    case 14: decode_as<codec::SetDatatypes>(p); break;
    case 15: decode_as<codec::ItemErrors>(p); break;
    case 16: decode_as<codec::Read>(p); break;
    case 17: decode_as<codec::ReadResult>(p); break;
    case 18: decode_as<codec::Write>(p); break;
    case 19: decode_as<codec::AsyncRead>(p); break;
    case 20: decode_as<codec::AsyncWrite>(p); break;
    case 21: decode_as<codec::Refresh>(p); break;
    case 22: decode_as<codec::Cancel>(p); break;
    case 23: decode_as<codec::ItemValues>(p); break;
    case 24: decode_as<codec::WriteComplete>(p); break;
    case 25: decode_as<codec::CancelComplete>(p); break;
    case 26: decode_as<codec::Browse>(p); break;
    case 27: decode_as<codec::BrowseResult>(p); break;
    case 28: decode_as<codec::GetProperties>(p); break;
    case 29: decode_as<codec::Properties>(p); break;
    case 31: decode_as<codec::ItemAttributesRequest>(p); break;
    case 32: decode_as<codec::ItemAttributesResult>(p); break;
    default: decode_as<codec::ValidateItems>(p); break;
    }
}

std::vector<std::string> seeds_values() {
    std::vector<std::string> s;
    for (int k = 0; k < 6; ++k) {
        codec::Writer w;
        codec::encode_value(w, sample_value(k));
        s.push_back(w.take());
    }
    return s;
}

bool g_invariant_broken = false;

void run_values(const std::string& in) {
    codec::Reader r(in.data(), in.size(), codec::Limits());
    codec::Value v;
    if (!codec::decode_value(r, &v)) {
        return;
    }
    // Whatever decodes must encode and decode to the same value.
    codec::Writer w;
    codec::encode_value(w, v);
    codec::Reader r2(w.data().data(), w.size(), codec::Limits());
    codec::Value back;
    if (!codec::decode_value(r2, &back) || !(back == v)) {
        std::printf("\n*** FINDING: value does not survive a second round trip\n");
        g_invariant_broken = true;
    }
}

std::vector<std::string> seeds_decompress() {
    std::vector<std::string> s;
    std::string text;
    for (int i = 0; i < 500; ++i) {
        text += "Area" + std::to_string(i % 7) + ".Item" + std::to_string(i % 13) + " ";
    }
    s.push_back(codec::compress(text));
    s.push_back(codec::compress(std::string(5000, 'x')));
    s.push_back(codec::compress("short"));
    return s;
}

void run_decompress(const std::string& in) {
    std::string out;
    std::string why;
    if (codec::decompress(in, 1024 * 1024, &out, &why)) {
        std::string again;
        if (!codec::decompress(codec::compress(out), 1024 * 1024, &again, &why) || again != out) {
            std::printf("\n*** FINDING: compress/decompress round trip differs\n");
            g_invariant_broken = true;
        }
    }
}

std::vector<std::string> seeds_json() {
    return {"{\"a\": [1, 2.5, -3e2, true, false, null], \"b\": {\"c\": \"d\\u00e9\\n\"}}",
            "[[[[[]]]]]", "\"\\uD83D\\uDE00\"", "{\"x\": 9223372036854775807}"};
}

void run_json(const std::string& in) {
    spancom::json::Value v;
    spancom::json::ParseError e;
    if (spancom::json::parse(in, &v, &e)) {
        const std::string once = spancom::json::write(v);
        spancom::json::Value w;
        if (!spancom::json::parse(once, &w, &e) || spancom::json::write(w) != once) {
            std::printf("\n*** FINDING: JSON write/read round trip differs\n");
            g_invariant_broken = true;
        }
    }
}

std::vector<std::string> seeds_config() {
    return {
        "{\"schema\": 1, \"node\": {\"name\": \"n\", \"role\": \"both\"}, \"links\": [{\"name\": "
        "\"a\", \"mode\": \"dial\", \"address\": \"plant-host\", \"allow\": [\"10.0.0.0/8\"]}], "
        "\"exposures\": [{\"link\": \"a\", \"server\": \"S.1\", \"rules\": {\"read\": [\"*\"]}}], "
        "\"remotes\": [{\"link\": \"a\", \"server\": \"R.1\"}]}"};
}

void run_config(const std::string& in) {
    spancom::config::Config c;
    spancom::config::ConfigError e;
    if (spancom::config::parse(in, &c, &e)) {
        spancom::config::Config back;
        if (!spancom::config::parse(spancom::config::to_json(c), &back, &e) || !(back == c)) {
            std::printf("\n*** FINDING: configuration write/read round trip differs\n");
            g_invariant_broken = true;
        }
    }
}

std::vector<std::string> seeds_pairing() {
    spancom::security::PairingFile f;
    f.node_name = "plant";
    f.link = "to-plant";
    f.address = "10.1.2.3";
    f.port = 4855;
    f.fingerprint = std::string(64, 'a');
    f.token = std::string(64, '1');
    f.expires_utc = spancom::current_time_utc() + 3600ull * 10000000ull;
    return {spancom::security::write_pairing_file(f)};
}

void run_pairing(const std::string& in) {
    spancom::security::PairingFile f;
    std::string why;
    spancom::security::read_pairing_file(in, spancom::current_time_utc(), &f, &why);
}

struct Target {
    const char* name;
    std::vector<std::string> (*seeds)();
    void (*run)(const std::string&);
};

const Target kTargets[] = {
    {"frames", seeds_frames, run_frames},
    {"messages", seeds_messages, run_messages},
    {"values", seeds_values, run_values},
    {"decompress", seeds_decompress, run_decompress},
    {"json", seeds_json, run_json},
    {"config", seeds_config, run_config},
    {"pairing", seeds_pairing, run_pairing},
    {"session", seeds_session, run_session},
};

// --------------------------------------------------------------- mutator

std::string mutate(const std::string& base, const std::vector<std::string>& corpus,
                   std::mt19937& rng) {
    std::string s = base;
    std::uniform_int_distribution<int> ops(1, 8);
    const int n = ops(rng);
    for (int k = 0; k < n; ++k) {
        const int op = static_cast<int>(rng() % 8);
        const std::size_t pos = s.empty() ? 0 : rng() % s.size();
        switch (op) {
        case 0:  // flip a bit
            if (!s.empty()) s[pos] = static_cast<char>(s[pos] ^ (1 << (rng() % 8)));
            break;
        case 1:  // random byte
            if (!s.empty()) s[pos] = static_cast<char>(rng());
            break;
        case 2: {  // interesting value
            static const std::uint32_t values[] = {0, 0x7F, 0x80, 0xFF, 0xFFFF, 0x7FFFFFFF,
                                                   0xFFFFFFFF, 0x10000, 1};
            const std::uint32_t v = values[rng() % 9];
            const std::size_t width = static_cast<std::size_t>(1) << (rng() % 3);  // 1, 2 or 4 bytes
            for (std::size_t i = 0; i < width && pos + i < s.size(); ++i) {
                s[pos + i] = static_cast<char>((v >> (8 * i)) & 0xFF);
            }
            break;
        }
        case 3:  // insert random bytes
            s.insert(pos, std::string(1 + rng() % 8, static_cast<char>(rng())));
            break;
        case 4:  // delete bytes
            if (!s.empty()) s.erase(pos, 1 + rng() % 8);
            break;
        case 5:  // duplicate a chunk
            if (!s.empty()) s.insert(pos, s.substr(rng() % s.size(), 1 + rng() % 32));
            break;
        case 6: {  // splice with another corpus entry
            const std::string& other = corpus[rng() % corpus.size()];
            if (!other.empty()) s = s.substr(0, pos) + other.substr(rng() % other.size());
            break;
        }
        default:  // truncate
            if (!s.empty()) s.resize(pos);
            break;
        }
        if (s.size() > 256 * 1024) {
            s.resize(256 * 1024);
        }
    }
    return s;
}

// ---------------------------------------------------------------- runner

struct Outcome {
    std::uint64_t iterations = 0;
    int findings = 0;
    long long growth_kib = 0;
};

Outcome run_target(const Target& t, unsigned seconds, std::uint32_t seed) {
    g_target = t.name;
    Outcome o;
    std::mt19937 rng(seed);
    std::vector<std::string> corpus = t.seeds();
    // Seeds must be handled too (they are valid inputs).
    for (const std::string& s : corpus) {
        g_input = s;
        t.run(s);
    }
    const std::uint64_t start = now_ms();
    const std::uint64_t end = start + seconds * 1000ull;
    const std::uint64_t warm = start + seconds * 200ull;  // first fifth: warm-up
    std::size_t baseline = 0;
    std::size_t highest = 0;
    std::uint64_t next_sample = start + 250;
    while (now_ms() < end) {
        g_input = mutate(corpus[rng() % corpus.size()], corpus, rng);
        const std::uint64_t t0 = now_ms();
        g_call_start = t0;
        t.run(g_input);
        g_call_start = 0;
        const std::uint64_t took = now_ms() - t0;
        ++o.iterations;
        if (took > 1000) {
            std::printf("\n*** FINDING: slow input in target %s (%llu ms)\n", t.name,
                        static_cast<unsigned long long>(took));
            save_input("slow");
            ++o.findings;
        }
        if (g_invariant_broken) {
            save_input("invariant");
            g_invariant_broken = false;
            ++o.findings;
        }
        // Keep some mutated inputs, so that later mutations reach deeper.
        if (corpus.size() < 500 && g_input.size() <= 4096 && (rng() % 64) == 0) {
            corpus.push_back(g_input);
        }
        if (now_ms() >= next_sample) {
            next_sample = now_ms() + 250;
            const std::size_t m = memory_bytes();
            if (now_ms() >= warm) {
                if (baseline == 0) {
                    baseline = m;
                }
                highest = m > highest ? m : highest;
            }
        }
    }
    // Memory growth after warm-up. The corpus grows a little (at most 500
    // inputs of at most 4 KiB, 2 MiB), well inside the 4 MiB allowed.
    o.growth_kib = baseline == 0 ? 0 : (static_cast<long long>(highest) -
                                        static_cast<long long>(baseline)) / 1024;
    return o;
}

}  // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    SetUnhandledExceptionFilter(on_crash);
    // Debug-library checks (bounds, iterators) report to the console and
    // stop the program instead of opening a dialog that would wait for ever.
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#if defined(_DEBUG)
    // A Debug-library check reports through this hook just before the
    // library stops the program: record the finding and the input first.
    _CrtSetReportHook2(_CRT_RPTHOOK_INSTALL, [](int type, char*, int*) -> int {
        if (type == _CRT_ASSERT || type == _CRT_ERROR) {
            std::printf("\n*** FINDING: Debug-library check failed in target %s\n", g_target);
            save_input("check");
        }
        return FALSE;  // let the library report and stop as usual
    });
#endif
    // A failed library check (for example an index out of range in the
    // Debug library) ends the process silently by default: report it.
    _set_invalid_parameter_handler([](const wchar_t*, const wchar_t*, const wchar_t*, unsigned int,
                                      uintptr_t) {
        std::printf("\n*** FINDING: invalid parameter (a library check failed) in target %s\n",
                    g_target);
        save_input("check");
        std::printf("RESULT: FAIL\n");
        std::_Exit(3);
    });
    std::signal(SIGABRT, [](int) {
        std::printf("\n*** FINDING: abort (a library check failed) in target %s\n", g_target);
        save_input("abort");
        std::printf("RESULT: FAIL\n");
        std::_Exit(3);
    });
#if defined(SPANCOM_ASAN)
    __asan_set_death_callback(on_asan_death);
#endif
    std::string target = "all";
    unsigned seconds = 15;
    unsigned slice = 0;
    std::uint32_t seed = static_cast<std::uint32_t>(GetTickCount64());
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string a = argv[i];
        if (a == "--target") target = argv[i + 1];
        else if (a == "--seconds") seconds = static_cast<unsigned>(std::strtoul(argv[i + 1], nullptr, 10));
        else if (a == "--slice") slice = static_cast<unsigned>(std::strtoul(argv[i + 1], nullptr, 10));
        else if (a == "--seed") seed = static_cast<std::uint32_t>(std::strtoul(argv[i + 1], nullptr, 10));
        else if (a == "--out") g_out_dir = argv[i + 1];
    }
    // A hang (one input running for 30 s) is a finding: report and stop.
    std::thread([]() {
        for (;;) {
            Sleep(1000);
            const std::uint64_t s = g_call_start;
            if (s != 0 && now_ms() - s > 30000) {
                std::printf("\n*** FINDING: hang in target %s (one input for over 30 s)\n",
                            g_target);
                save_input("hang");
                std::printf("RESULT: FAIL\n");
                std::_Exit(4);
            }
        }
    }).detach();
    std::vector<const Target*> chosen;
    for (const Target& t : kTargets) {
        if (target == "all" || target == t.name) {
            chosen.push_back(&t);
        }
    }
    if (chosen.empty()) {
        std::printf("unknown target %s\n", target.c_str());
        return 2;
    }
    std::printf("spancom-fuzz: %u s, seed %u\n", seconds, seed);
    int findings = 0;
    bool memory_ok = true;
    // With --slice the targets take turns in slices until the time is used;
    // otherwise the time is shared out equally.
    const unsigned per = slice != 0 ? slice
                                    : (seconds / static_cast<unsigned>(chosen.size()) == 0
                                           ? 1
                                           : seconds / static_cast<unsigned>(chosen.size()));
    const std::uint64_t end = now_ms() + seconds * 1000ull;
    std::size_t turn = 0;
    while (now_ms() < end) {
        const Target& t = *chosen[turn % chosen.size()];
        // A turn never runs past the total time.
        const std::uint64_t left_ms = end - now_ms();
        const unsigned left = static_cast<unsigned>(left_ms / 1000) == 0
                                  ? 1
                                  : static_cast<unsigned>(left_ms / 1000);
        const Outcome o = run_target(t, per < left ? per : left,
                                     seed + static_cast<std::uint32_t>(turn));
        findings += o.findings;
        const bool grew = o.growth_kib > kGrowthLimitKib;
        memory_ok = memory_ok && !grew;
        std::printf("target %-10s %10llu inputs  findings %d  memory growth %lld KiB%s\n", t.name,
                    static_cast<unsigned long long>(o.iterations), o.findings, o.growth_kib,
                    grew ? "  (TOO MUCH)" : "");
        ++turn;
        if (slice == 0 && turn == chosen.size()) {
            break;
        }
    }
    const bool pass = findings == 0 && memory_ok;
    std::printf("RESULT: %s\n", pass ? "PASS" : "FAIL");
    return pass ? 0 : 1;
}
