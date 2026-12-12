#include "diag/support_bundle.h"

#include <windows.h>

#include <cctype>
#include <cstdio>

#include "core/config.h"
#include "core/config_store.h"
#include "core/json.h"
#include "core/text.h"
#include "core/unique_handle.h"
#include "core/version.h"
#include "diag/dcom_check.h"
#include "diag/preflight.h"
#include "licence/licence.h"
#include "security/identity.h"
#include "service/service_control.h"

namespace spancom {
namespace diag {

namespace {

std::uint32_t crc_table(std::uint32_t n) {
    std::uint32_t c = n;
    for (int k = 0; k < 8; ++k) c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
    return c;
}

void put16(std::string* s, std::uint32_t v) {
    s->push_back(static_cast<char>(v & 0xFF));
    s->push_back(static_cast<char>((v >> 8) & 0xFF));
}
void put32(std::string* s, std::uint32_t v) {
    put16(s, v & 0xFFFF);
    put16(s, v >> 16);
}

bool is_hex(char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

// Name and size of each file of a folder (not recursive).
std::vector<std::pair<std::wstring, std::uint64_t>> files_of(const std::wstring& folder) {
    std::vector<std::pair<std::wstring, std::uint64_t>> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((folder + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
        out.push_back(std::make_pair(std::wstring(fd.cFileName),
                                     (static_cast<std::uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return out;
}

std::string stamp_now(bool for_file) {
    SYSTEMTIME st;
    GetSystemTime(&st);
    char buf[40];
    if (for_file) {
        std::snprintf(buf, sizeof buf, "%04u%02u%02u-%02u%02u%02u", st.wYear, st.wMonth, st.wDay, st.wHour,
                      st.wMinute, st.wSecond);
    } else {
        std::snprintf(buf, sizeof buf, "%04u-%02u-%02u %02u:%02u:%02u UTC", st.wYear, st.wMonth, st.wDay, st.wHour,
                      st.wMinute, st.wSecond);
    }
    return buf;
}

// A name usable in a file name.
std::string safe(const std::string& s) {
    std::string out;
    for (char c : s) out += (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_') ? c : '_';
    return out.empty() ? "node" : out;
}

}  // namespace

std::uint32_t crc32(const std::string& bytes) {
    static std::uint32_t table[256];
    static bool ready = false;
    if (!ready) {  // the same values on every thread; a repeated fill is harmless
        for (std::uint32_t n = 0; n < 256; ++n) table[n] = crc_table(n);
        ready = true;
    }
    std::uint32_t c = 0xFFFFFFFFu;
    for (char ch : bytes) c = table[(c ^ static_cast<unsigned char>(ch)) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

// ---------------------------------------------------------------- ZIP

struct ZipWriter::Impl {
    UniqueHandle file;
    std::uint64_t offset = 0;
    std::string central;
    std::uint32_t count = 0;
    std::uint16_t dos_time = 0;
    std::uint16_t dos_date = 0;

    Error write(const std::string& bytes) {
        std::size_t done = 0;
        while (done < bytes.size()) {
            const DWORD chunk = static_cast<DWORD>(bytes.size() - done > (1u << 20) ? (1u << 20) : bytes.size() - done);
            DWORD n = 0;
            if (!WriteFile(file.get(), bytes.data() + done, chunk, &n, nullptr) || n != chunk) {
                return Error(ErrorCode::io_error, "the support bundle cannot be written", GetLastError());
            }
            done += chunk;
        }
        offset += bytes.size();
        return Error::success();
    }
};

ZipWriter::ZipWriter() {}
ZipWriter::~ZipWriter() {}

Error ZipWriter::open(const std::wstring& path) {
    impl_.reset(new Impl);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        impl_.reset();
        return Error(ErrorCode::io_error, "cannot create " + to_utf8(path), GetLastError());
    }
    impl_->file.reset(h);
    SYSTEMTIME st;
    GetLocalTime(&st);
    FILETIME ft;
    FILETIME local;
    GetSystemTimeAsFileTime(&ft);
    FileTimeToLocalFileTime(&ft, &local);
    WORD d = 0;
    WORD t = 0;
    FileTimeToDosDateTime(&local, &d, &t);
    impl_->dos_date = d;
    impl_->dos_time = t;
    return Error::success();
}

Error ZipWriter::add(const std::string& name, const std::string& bytes) {
    if (!impl_) return Error(ErrorCode::internal, "the ZIP file is not open");
    if (name.empty() || name.size() > 0xFFFF || bytes.size() > 0xFFFFFFFEu || impl_->offset > 0xFFFFFFFEu ||
        impl_->count >= 0xFFFF) {
        return Error(ErrorCode::too_large, "the support bundle would be too large for a plain ZIP file");
    }
    const std::uint32_t crc = crc32(bytes);
    const std::uint32_t size = static_cast<std::uint32_t>(bytes.size());
    const std::uint32_t at = static_cast<std::uint32_t>(impl_->offset);
    const std::uint32_t flags = 0x0800;  // names in UTF-8
    std::string h;
    put32(&h, 0x04034b50u);
    put16(&h, 20);  // version needed: 2.0
    put16(&h, flags);
    put16(&h, 0);  // stored
    put16(&h, impl_->dos_time);
    put16(&h, impl_->dos_date);
    put32(&h, crc);
    put32(&h, size);
    put32(&h, size);
    put16(&h, static_cast<std::uint32_t>(name.size()));
    put16(&h, 0);
    h += name;
    Error e = impl_->write(h);
    if (e.ok()) e = impl_->write(bytes);
    if (!e.ok()) return e;
    std::string& c = impl_->central;
    put32(&c, 0x02014b50u);
    put16(&c, 20);  // made by: 2.0
    put16(&c, 20);
    put16(&c, flags);
    put16(&c, 0);
    put16(&c, impl_->dos_time);
    put16(&c, impl_->dos_date);
    put32(&c, crc);
    put32(&c, size);
    put32(&c, size);
    put16(&c, static_cast<std::uint32_t>(name.size()));
    put16(&c, 0);  // extra
    put16(&c, 0);  // comment
    put16(&c, 0);  // disk
    put16(&c, 0);  // internal attributes
    put32(&c, 0);  // external attributes
    put32(&c, at);
    c += name;
    ++impl_->count;
    return Error::success();
}

Error ZipWriter::close() {
    if (!impl_) return Error(ErrorCode::internal, "the ZIP file is not open");
    if (impl_->offset > 0xFFFFFFFEu) return Error(ErrorCode::too_large, "the support bundle is too large");
    const std::uint32_t at = static_cast<std::uint32_t>(impl_->offset);
    std::string end = impl_->central;
    put32(&end, 0x06054b50u);
    put16(&end, 0);
    put16(&end, 0);
    put16(&end, impl_->count);
    put16(&end, impl_->count);
    put32(&end, static_cast<std::uint32_t>(impl_->central.size()));
    put32(&end, at);
    put16(&end, 0);
    const Error e = impl_->write(end);
    impl_.reset();  // closes the file
    return e;
}

// ---------------------------------------------------------------- redaction

std::string redact(const std::string& text, const std::set<std::string>& keep) {
    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        if (!is_hex(text[i])) {
            out += text[i++];
            continue;
        }
        std::size_t j = i;
        while (j < text.size() && is_hex(text[j])) ++j;
        const std::string run = text.substr(i, j - i);
        if (run.size() == 64 && keep.count(lower(run)) == 0) {
            out += "<removed>";
        } else {
            out += run;
        }
        i = j;
    }
    return out;
}

// ---------------------------------------------------------------- bundle

Result<BundleReport> write_support_bundle(const std::wstring& root, const std::wstring& zip_path,
                                          const std::wstring& service_name) {
    BundleReport report;
    // What the bundle may name: this node's and the configured peers'
    // fingerprints (public).
    std::set<std::string> keep;
    std::string node = "node";
    config::Config cfg;
    bool have_config = false;
    {
        config::Store store(root + L"\\config.json");
        if (store.load().error.ok() && store.has_active()) {
            cfg = store.active();
            have_config = true;
            node = cfg.node_name;
            for (const config::Link& l : cfg.links) {
                if (!l.peer_fingerprint.empty()) keep.insert(lower(l.peer_fingerprint));
            }
        }
    }
    Result<std::shared_ptr<security::NodeIdentity>> id = security::NodeIdentity::load(root + L"\\identity");
    if (id.ok()) keep.insert(lower(id.value()->fingerprint()));
    {
        Result<std::string> st = config::read_file(root + L"\\data\\status.json", 4u << 20);
        json::Value doc;
        json::ParseError pe;
        if (st.ok() && json::parse(st.value(), &doc, &pe) && doc.is_object()) {
            const json::Value* f = doc.find("fingerprint");
            if (f != nullptr && f->is_string()) keep.insert(lower(f->as_string()));
            const json::Value* links = doc.find("links");
            for (std::size_t i = 0; links != nullptr && links->is_array() && i < links->elements().size(); ++i) {
                const json::Value* p = links->elements()[i].find("peer_fingerprint");
                if (p != nullptr && p->is_string() && !p->as_string().empty()) keep.insert(lower(p->as_string()));
            }
        }
    }

    report.path = zip_path;
    if (report.path.empty()) {
        CreateDirectoryW((root + L"\\data").c_str(), nullptr);
        CreateDirectoryW((root + L"\\data\\support").c_str(), nullptr);
        report.path = root + L"\\data\\support\\spancom-support-" + from_utf8(safe(node)) + L"-" +
                      from_utf8(stamp_now(true)) + L".zip";
    }

    // Left out, listed by name and size (ADR-0040 point 3).
    for (const auto& f : files_of(root + L"\\identity")) {
        report.left_out.push_back("identity\\" + to_utf8(f.first) + " (" + std::to_string(f.second) +
                                  " bytes): secrets, never included");
    }
    for (const auto& f : files_of(root + L"\\data\\dumps")) {
        report.left_out.push_back("data\\dumps\\" + to_utf8(f.first) + " (" + std::to_string(f.second) +
                                  " bytes): a crash dump can hold the node's key; ask for it separately");
    }
    {
        const auto buffers = files_of(root + L"\\data\\buffer");
        std::uint64_t total = 0;
        for (const auto& f : buffers) total += f.second;
        if (!buffers.empty()) {
            report.left_out.push_back("data\\buffer: " + std::to_string(buffers.size()) + " file(s), " +
                                      std::to_string(total) + " bytes of buffered process values");
        }
    }

    ZipWriter zip;
    Error e = zip.open(report.path);
    if (!e.ok()) return e;

    // about.txt
    std::string about = "SpanCOM OPC Tunneler support bundle\r\n";
    about += "Written: " + stamp_now(false) + "\r\n";
    about += "Program: " + version::full() + "\r\n";
    wchar_t computer[MAX_COMPUTERNAME_LENGTH + 1] = {};
    DWORD clen = MAX_COMPUTERNAME_LENGTH + 1;
    if (GetComputerNameW(computer, &clen)) about += "Computer: " + to_utf8(computer) + "\r\n";
    about += "Node: " + node + "\r\n";
    Result<service::ServiceState> svc = service::query_service(service_name);
    about += "Service " + to_utf8(service_name) + ": " +
             (svc.ok() ? std::string(service::service_state_name(svc.value())) : svc.error().to_string()) + "\r\n\r\n";
    about += "Windows (operating system and patch level):\r\n" + format(check_system()) + "\r\n";
    if (have_config) {
        Result<std::string> sid = service_account_sid(cfg);
        if (sid.ok()) about += "Pre-flight check:\r\n" + format(preflight(cfg, sid.value())) + "\r\n";
    }
    about += "DCOM hardening check (last 7 days):\r\n" + format(check_dcom(7)) + "\r\n";
    about += "Left out of this bundle:\r\n";
    if (report.left_out.empty()) about += "  nothing\r\n";
    for (const std::string& l : report.left_out) about += "  " + l + "\r\n";
    e = zip.add("about.txt", redact(about, keep));
    report.entries.push_back("about.txt");
    // The licence as this node checks it (WP-5.1, ADR-0044 point 9). It holds
    // no secret: the signature is public and the signing key is never on a
    // node.
    if (e.ok()) {
        std::string lic;
        for (const std::string& line : licence::report_lines(root)) lic += line + "\r\n";
        e = zip.add("licence.txt", redact(lic, keep));
        report.entries.push_back("licence.txt");
    }

    // The files, each redacted (ADR-0040 point 4).
    std::vector<std::pair<std::wstring, std::string>> files = {
        {root + L"\\config.json", "config.json"},
        {root + L"\\data\\status.json", "status.json"},
        {root + L"\\data\\registered.txt", "registered.txt"},
        {root + L"\\data\\audit.log", "audit.log"},
        {root + L"\\data\\logs\\spancom.log", "logs/spancom.log"},
        {root + L"\\data\\logs\\trace.log", "logs/trace.log"},
    };
    for (int i = 1; i <= 5; ++i) {
        files.push_back(std::make_pair(root + L"\\data\\logs\\spancom.log." + std::to_wstring(i),
                                       "logs/spancom.log." + std::to_string(i)));
    }
    for (int i = 1; i <= 2; ++i) {
        files.push_back(std::make_pair(root + L"\\data\\logs\\trace.log." + std::to_wstring(i),
                                       "logs/trace.log." + std::to_string(i)));
    }
    for (const auto& f : files) {
        if (!e.ok()) break;
        if (!exists(f.first)) continue;
        Result<std::string> text = config::read_file(f.first, 64u << 20);
        if (!text.ok()) continue;
        e = zip.add(f.second, redact(text.value(), keep));
        report.entries.push_back(f.second);
    }
    const Error closed = zip.close();
    if (!e.ok()) return e;
    if (!closed.ok()) return closed;
    return report;
}

}  // namespace diag
}  // namespace spancom
