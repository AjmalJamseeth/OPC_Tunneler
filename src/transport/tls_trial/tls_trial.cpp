// WP-0.2 trial program: TLS with Mbed TLS 4.1 on the legacy and modern builds.
// Not shipped. Proves that the library and tool-chain give a TLS connection
// within the policy of Part 2, 5.9 on every target system.
//
//   spancom-tlstrial info
//   spancom-tlstrial selftest [--expect pass|refused] [--tls 1.2|1.3]
//                    [--raw-hello tls11|rsa-kx|ecdhe-cbc]
//                    [--client-wrong-pin] [--client-no-cert]
//   spancom-tlstrial stress [--pairs P] [--rounds N] [--tls 1.2|1.3]
//   spancom-tlstrial server --port N [--tls 1.2|1.3]
//   spancom-tlstrial client --host H --port N --pin FINGERPRINT [--tls 1.2|1.3]
//   spancom-tlstrial verify-signature [FILE]   (default: this program)
//
// Exit code 0 when the outcome equals the expectation (selftest), or when the
// connection succeeded (server, client). Every run ends with a line
// "RESULT: ..." for the lab report.

#include "core/version.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <softpub.h>
#include <wintrust.h>

#include "mbedtls/build_info.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/version.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"
#include "spancom_tls_threading.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

// ---------------------------------------------------------------- settings

const int kReadTimeoutMs = 10000;
const size_t kEchoBytes = 1024 * 1024;
const size_t kChunk = 16 * 1024;

// Permitted suites (Part 2, 5.9): forward-secret ECDHE with ECDSA
// authentication and AEAD ciphers; for TLS 1.3 the AEAD suites (key exchange
// restricted to ephemeral below). Zero-terminated, as Mbed TLS expects.
const int kSuites[] = {
    MBEDTLS_TLS1_3_AES_256_GCM_SHA384,
    MBEDTLS_TLS1_3_AES_128_GCM_SHA256,
    MBEDTLS_TLS1_3_CHACHA20_POLY1305_SHA256,
    MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
    MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
    MBEDTLS_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
    0};

bool suite_permitted(const char* name) {
    if (name == nullptr) {
        return false;
    }
    for (const int* s = kSuites; *s != 0; ++s) {
        const char* n = mbedtls_ssl_get_ciphersuite_name(*s);
        if (n != nullptr && std::strcmp(n, name) == 0) {
            return true;
        }
    }
    return false;
}

struct Options {
    std::string mode;
    std::string expect = "pass";
    std::string tls;  // "", "1.2" or "1.3"
    std::string raw_hello;
    bool client_wrong_pin = false;
    bool client_no_cert = false;
    std::string host = "127.0.0.1";
    std::string port;
    std::string pin;
    std::string file;
    unsigned pairs = 4;    // stress: parallel connection pairs
    unsigned rounds = 50;  // stress: handshakes per pair
};

// ---------------------------------------------------------------- helpers

const char* threading_state() {
#if defined(MBEDTLS_THREADING_C)
    return "on (Windows slim reader/writer locks)";
#else
    return "OFF (crypto library not safe for use from several threads)";
#endif
}

std::string mbed_error(int code) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "-0x%04X", static_cast<unsigned>(-code));
    return buf;
}

std::string to_hex(const unsigned char* p, size_t n) {
    static const char digits[] = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        s += digits[p[i] >> 4];
        s += digits[p[i] & 0x0F];
    }
    return s;
}

// SHA-256 of a certificate's DER encoding, as 64 lower-case hex digits.
std::string fingerprint(const mbedtls_x509_crt& crt) {
    unsigned char hash[32];
    size_t len = 0;
    const psa_status_t st = psa_hash_compute(PSA_ALG_SHA_256, crt.raw.p, crt.raw.len,
                                             hash, sizeof(hash), &len);
    if (st != PSA_SUCCESS || len != sizeof(hash)) {
        return std::string();
    }
    return to_hex(hash, len);
}

std::string os_version() {
    typedef LONG(WINAPI * RtlGetVersionFn)(OSVERSIONINFOEXW*);
    OSVERSIONINFOEXW vi;
    std::memset(&vi, 0, sizeof(vi));
    vi.dwOSVersionInfoSize = sizeof(vi);
    HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
    RtlGetVersionFn fn = nullptr;
    if (ntdll != nullptr) {
        fn = reinterpret_cast<RtlGetVersionFn>(
            reinterpret_cast<void*>(::GetProcAddress(ntdll, "RtlGetVersion")));
    }
    if (fn == nullptr || fn(&vi) != 0) {
        return "unknown";
    }
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%lu.%lu build %lu SP %u.%u %s",
                  vi.dwMajorVersion, vi.dwMinorVersion, vi.dwBuildNumber,
                  static_cast<unsigned>(vi.wServicePackMajor),
                  static_cast<unsigned>(vi.wServicePackMinor),
                  vi.wProductType == VER_NT_WORKSTATION ? "workstation" : "server");
    return buf;
}

// ---------------------------------------------------------------- RAII

struct Net {
    mbedtls_net_context ctx;
    Net() { mbedtls_net_init(&ctx); }
    ~Net() { mbedtls_net_free(&ctx); }
    Net(const Net&) = delete;
    Net& operator=(const Net&) = delete;
};

struct Crt {
    mbedtls_x509_crt crt;
    Crt() { mbedtls_x509_crt_init(&crt); }
    ~Crt() { mbedtls_x509_crt_free(&crt); }
    Crt(const Crt&) = delete;
    Crt& operator=(const Crt&) = delete;
};

struct Pk {
    mbedtls_pk_context pk;
    Pk() { mbedtls_pk_init(&pk); }
    ~Pk() { mbedtls_pk_free(&pk); }
    Pk(const Pk&) = delete;
    Pk& operator=(const Pk&) = delete;
};

struct SslConfig {
    mbedtls_ssl_config conf;
    SslConfig() { mbedtls_ssl_config_init(&conf); }
    ~SslConfig() { mbedtls_ssl_config_free(&conf); }
    SslConfig(const SslConfig&) = delete;
    SslConfig& operator=(const SslConfig&) = delete;
};

struct Ssl {
    mbedtls_ssl_context ssl;
    Ssl() { mbedtls_ssl_init(&ssl); }
    ~Ssl() { mbedtls_ssl_free(&ssl); }
    Ssl(const Ssl&) = delete;
    Ssl& operator=(const Ssl&) = delete;
};

// A node identity: a fresh P-256 key and a self-signed certificate, as the
// product creates at installation (Part 2, 5.9).
struct Identity {
    Pk key;
    Crt cert;
    std::string fpr;
};

bool make_identity(const char* cn, Identity& id) {
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attr, 256);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_EXPORT | PSA_KEY_USAGE_SIGN_HASH |
                                       PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attr, PSA_ALG_ECDSA(PSA_ALG_ANY_HASH));
    mbedtls_svc_key_id_t key_id = MBEDTLS_SVC_KEY_ID_INIT;
    psa_status_t st = psa_generate_key(&attr, &key_id);
    if (st != PSA_SUCCESS) {
        std::printf("key generation failed: %d\n", static_cast<int>(st));
        return false;
    }
    int ret = mbedtls_pk_copy_from_psa(key_id, &id.key.pk);
    psa_destroy_key(key_id);
    if (ret != 0) {
        std::printf("key copy failed: %s\n", mbed_error(ret).c_str());
        return false;
    }

    mbedtls_x509write_cert w;
    mbedtls_x509write_crt_init(&w);
    std::string subject = std::string("CN=") + cn + ",O=SpanCOM trial";
    unsigned char serial[16];
    psa_generate_random(serial, sizeof(serial));
    serial[0] &= 0x7F;  // positive
    serial[0] |= 0x01;  // non-zero leading byte
    mbedtls_x509write_crt_set_version(&w, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&w, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&w, &id.key.pk);
    mbedtls_x509write_crt_set_issuer_key(&w, &id.key.pk);
    ret = mbedtls_x509write_crt_set_subject_name(&w, subject.c_str());
    if (ret == 0) ret = mbedtls_x509write_crt_set_issuer_name(&w, subject.c_str());
    if (ret == 0) ret = mbedtls_x509write_crt_set_serial_raw(&w, serial, sizeof(serial));
    if (ret == 0) ret = mbedtls_x509write_crt_set_validity(&w, "20250101000000", "20450101000000");
    std::vector<unsigned char> der(4096);
    int len = 0;
    if (ret == 0) {
        len = mbedtls_x509write_crt_der(&w, der.data(), der.size());
        ret = len < 0 ? len : 0;
    }
    mbedtls_x509write_crt_free(&w);
    if (ret != 0) {
        std::printf("certificate creation failed: %s\n", mbed_error(ret).c_str());
        return false;
    }
    // The DER is written at the end of the buffer.
    ret = mbedtls_x509_crt_parse_der(&id.cert.crt, der.data() + der.size() - len,
                                     static_cast<size_t>(len));
    if (ret != 0) {
        std::printf("certificate parse failed: %s\n", mbed_error(ret).c_str());
        return false;
    }
    id.fpr = fingerprint(id.cert.crt);
    return !id.fpr.empty();
}

// Pinning: the peer's leaf certificate must have the expected fingerprint
// ("*" accepts any certificate but still requires one). Chain trust is not
// used; the pin replaces it (Part 2, 5.9).
struct PinCheck {
    std::string expected;
    std::string seen;
};

int verify_pin(void* ctx, mbedtls_x509_crt* crt, int depth, uint32_t* flags) {
    PinCheck* pc = static_cast<PinCheck*>(ctx);
    if (depth != 0) {
        *flags = 0;  // only the leaf matters
        return 0;
    }
    pc->seen = fingerprint(*crt);
    if (!pc->seen.empty() && (pc->expected == "*" || pc->expected == pc->seen)) {
        *flags = 0;
    } else {
        *flags |= MBEDTLS_X509_BADCERT_NOT_TRUSTED;
    }
    return 0;
}

// own: the certificate this side presents (null: none). anchor: a formal
// trust anchor, required by Mbed TLS in REQUIRED mode; the pin callback
// overrides the chain result, so the anchor grants no trust by itself.
bool configure(SslConfig& c, int endpoint, const Options& o, Identity* own,
               Identity& anchor, PinCheck* pin) {
    int ret = mbedtls_ssl_config_defaults(&c.conf, endpoint, MBEDTLS_SSL_TRANSPORT_STREAM,
                                          MBEDTLS_SSL_PRESET_DEFAULT);
    if (ret != 0) {
        std::printf("config defaults failed: %s\n", mbed_error(ret).c_str());
        return false;
    }
    mbedtls_ssl_protocol_version min_v = MBEDTLS_SSL_VERSION_TLS1_2;
    mbedtls_ssl_protocol_version max_v = MBEDTLS_SSL_VERSION_TLS1_3;
    if (o.tls == "1.2") {
        max_v = MBEDTLS_SSL_VERSION_TLS1_2;
    } else if (o.tls == "1.3") {
        min_v = MBEDTLS_SSL_VERSION_TLS1_3;
    }
    mbedtls_ssl_conf_min_tls_version(&c.conf, min_v);
    mbedtls_ssl_conf_max_tls_version(&c.conf, max_v);
    mbedtls_ssl_conf_ciphersuites(&c.conf, kSuites);
    mbedtls_ssl_conf_tls13_key_exchange_modes(&c.conf,
                                              MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_EPHEMERAL);
    mbedtls_ssl_conf_read_timeout(&c.conf, kReadTimeoutMs);
    if (endpoint == MBEDTLS_SSL_IS_CLIENT) {
        mbedtls_ssl_conf_session_tickets(&c.conf, MBEDTLS_SSL_SESSION_TICKETS_DISABLED);
    }
    if (own != nullptr) {
        ret = mbedtls_ssl_conf_own_cert(&c.conf, &own->cert.crt, &own->key.pk);
        if (ret != 0) {
            std::printf("own certificate failed: %s\n", mbed_error(ret).c_str());
            return false;
        }
    }
    mbedtls_ssl_conf_ca_chain(&c.conf, &anchor.cert.crt, nullptr);
    mbedtls_ssl_conf_authmode(&c.conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_verify(&c.conf, verify_pin, pin);
    return true;
}

struct Outcome {
    bool handshake_ok = false;
    bool data_ok = false;
    int error = 0;
    std::string version;
    std::string suite;
    double handshake_ms = 0.0;
};

void print_outcome(const char* who, const Outcome& r, const PinCheck& pin) {
    if (r.handshake_ok) {
        std::printf("%s: handshake ok, protocol=%s suite=%s handshake_ms=%.1f peer_fpr=%s\n",
                    who, r.version.c_str(), r.suite.c_str(), r.handshake_ms,
                    pin.seen.c_str());
        std::printf("%s: data %s\n", who, r.data_ok ? "ok" : "FAILED");
    } else {
        std::printf("%s: handshake failed %s (peer_fpr=%s)\n", who,
                    mbed_error(r.error).c_str(), pin.seen.empty() ? "-" : pin.seen.c_str());
    }
}

int do_handshake(Ssl& s, Outcome& r) {
    const auto t0 = std::chrono::steady_clock::now();
    int ret;
    do {
        ret = mbedtls_ssl_handshake(&s.ssl);
    } while (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE);
    const auto t1 = std::chrono::steady_clock::now();
    r.handshake_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    if (ret != 0) {
        r.error = ret;
        return ret;
    }
    r.handshake_ok = true;
    r.version = mbedtls_ssl_get_version(&s.ssl);
    const char* suite = mbedtls_ssl_get_ciphersuite(&s.ssl);
    r.suite = suite != nullptr ? suite : "?";
    return 0;
}

bool read_exact(Ssl& s, unsigned char* p, size_t n) {
    size_t got = 0;
    while (got < n) {
        int ret = mbedtls_ssl_read(&s.ssl, p + got, n - got);
        if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE ||
            ret == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) {
            continue;
        }
        if (ret <= 0) {
            std::printf("read failed: %s\n", mbed_error(ret).c_str());
            return false;
        }
        got += static_cast<size_t>(ret);
    }
    return true;
}

bool write_all(Ssl& s, const unsigned char* p, size_t n) {
    size_t done = 0;
    while (done < n) {
        int ret = mbedtls_ssl_write(&s.ssl, p + done, n - done);
        if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
            continue;
        }
        if (ret <= 0) {
            std::printf("write failed: %s\n", mbed_error(ret).c_str());
            return false;
        }
        done += static_cast<size_t>(ret);
    }
    return true;
}

// Server side of one connection: handshake, then echo kEchoBytes.
void serve_one(Net& client, const Options& o, Identity& own, Outcome& r, PinCheck& pin) {
    SslConfig c;
    Ssl s;
    if (!configure(c, MBEDTLS_SSL_IS_SERVER, o, &own, own, &pin)) {
        r.error = -1;
        return;
    }
    int ret = mbedtls_ssl_setup(&s.ssl, &c.conf);
    if (ret != 0) {
        r.error = ret;
        return;
    }
    mbedtls_ssl_set_bio(&s.ssl, &client.ctx, mbedtls_net_send, nullptr,
                        mbedtls_net_recv_timeout);
    if (do_handshake(s, r) != 0) {
        return;
    }
    std::vector<unsigned char> buf(kChunk);
    size_t total = 0;
    while (total < kEchoBytes) {
        if (!read_exact(s, buf.data(), kChunk) || !write_all(s, buf.data(), kChunk)) {
            return;
        }
        total += kChunk;
    }
    r.data_ok = true;
    mbedtls_ssl_close_notify(&s.ssl);
}

// Client side: handshake, send kEchoBytes of random data, compare the echo.
void run_client(Net& conn, const Options& o, Identity* own, Identity& anchor, Outcome& r,
                PinCheck& pin) {
    SslConfig c;
    Ssl s;
    if (!configure(c, MBEDTLS_SSL_IS_CLIENT, o, own, anchor, &pin)) {
        r.error = -1;
        return;
    }
    int ret = mbedtls_ssl_setup(&s.ssl, &c.conf);
    if (ret != 0) {
        r.error = ret;
        return;
    }
    // Identity is checked by the certificate pin, not by host name.
    ret = mbedtls_ssl_set_hostname(&s.ssl, nullptr);
    if (ret != 0) {
        r.error = ret;
        return;
    }
    mbedtls_ssl_set_bio(&s.ssl, &conn.ctx, mbedtls_net_send, nullptr,
                        mbedtls_net_recv_timeout);
    if (do_handshake(s, r) != 0) {
        return;
    }
    std::vector<unsigned char> out(kChunk);
    std::vector<unsigned char> in(kChunk);
    size_t total = 0;
    while (total < kEchoBytes) {
        psa_generate_random(out.data(), out.size());
        if (!write_all(s, out.data(), kChunk) || !read_exact(s, in.data(), kChunk)) {
            return;
        }
        if (std::memcmp(out.data(), in.data(), kChunk) != 0) {
            std::printf("echo mismatch at offset %zu\n", total);
            return;
        }
        total += kChunk;
    }
    r.data_ok = true;
    mbedtls_ssl_close_notify(&s.ssl);
}

// ---------------------------------------------------------------- raw hellos

void put16(std::vector<unsigned char>& v, unsigned x) {
    v.push_back(static_cast<unsigned char>((x >> 8) & 0xFF));
    v.push_back(static_cast<unsigned char>(x & 0xFF));
}

// A minimal hand-made ClientHello that a policy-conforming server must refuse.
std::vector<unsigned char> raw_hello(const std::string& kind) {
    unsigned client_version = 0x0303;
    std::vector<unsigned> suites;
    std::vector<unsigned char> ext;
    const unsigned char sigalg_ext[] = {0x00, 0x0d, 0x00, 0x04, 0x00, 0x02, 0x04, 0x03};
    const unsigned char groups_ext[] = {0x00, 0x0a, 0x00, 0x04, 0x00, 0x02, 0x00, 0x17};
    const unsigned char points_ext[] = {0x00, 0x0b, 0x00, 0x02, 0x01, 0x00};
    if (kind == "tls11") {
        client_version = 0x0302;
        suites.push_back(0xC009);  // ECDHE-ECDSA-AES128-CBC-SHA
        suites.push_back(0xC013);  // ECDHE-RSA-AES128-CBC-SHA
    } else if (kind == "rsa-kx") {
        suites.push_back(0x009C);  // RSA key exchange, AES128-GCM-SHA256
        suites.push_back(0x009D);  // RSA key exchange, AES256-GCM-SHA384
        ext.insert(ext.end(), sigalg_ext, sigalg_ext + sizeof(sigalg_ext));
    } else if (kind == "ecdhe-cbc") {
        suites.push_back(0xC023);  // ECDHE-ECDSA-AES128-CBC-SHA256
        suites.push_back(0xC009);  // ECDHE-ECDSA-AES128-CBC-SHA
        ext.insert(ext.end(), sigalg_ext, sigalg_ext + sizeof(sigalg_ext));
        ext.insert(ext.end(), groups_ext, groups_ext + sizeof(groups_ext));
        ext.insert(ext.end(), points_ext, points_ext + sizeof(points_ext));
    } else {
        return std::vector<unsigned char>();
    }
    std::vector<unsigned char> body;
    put16(body, client_version);
    unsigned char random[32];
    psa_generate_random(random, sizeof(random));
    body.insert(body.end(), random, random + sizeof(random));
    body.push_back(0);  // session id length
    put16(body, static_cast<unsigned>(suites.size() * 2));
    for (unsigned s : suites) {
        put16(body, s);
    }
    body.push_back(1);  // compression methods: null only
    body.push_back(0);
    if (!ext.empty()) {
        put16(body, static_cast<unsigned>(ext.size()));
        body.insert(body.end(), ext.begin(), ext.end());
    }
    std::vector<unsigned char> hs;
    hs.push_back(0x01);  // ClientHello
    hs.push_back(static_cast<unsigned char>((body.size() >> 16) & 0xFF));
    put16(hs, static_cast<unsigned>(body.size() & 0xFFFF));
    hs.insert(hs.end(), body.begin(), body.end());
    std::vector<unsigned char> rec;
    rec.push_back(0x16);  // handshake record
    put16(rec, 0x0301);
    put16(rec, static_cast<unsigned>(hs.size()));
    rec.insert(rec.end(), hs.begin(), hs.end());
    return rec;
}

// ---------------------------------------------------------------- sockets

bool listen_loopback(Net& listener, std::string& port_out, const std::string& port_in) {
    int ret = mbedtls_net_bind(&listener.ctx, port_in.empty() ? "127.0.0.1" : nullptr,
                               port_in.empty() ? "0" : port_in.c_str(), MBEDTLS_NET_PROTO_TCP);
    if (ret != 0) {
        std::printf("bind failed: %s\n", mbed_error(ret).c_str());
        return false;
    }
    sockaddr_storage addr;
    int len = sizeof(addr);
    if (::getsockname(static_cast<SOCKET>(listener.ctx.fd),
                      reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
        std::printf("getsockname failed: %d\n", ::WSAGetLastError());
        return false;
    }
    unsigned short port = 0;
    if (addr.ss_family == AF_INET) {
        port = ntohs(reinterpret_cast<sockaddr_in*>(&addr)->sin_port);
    } else {
        port = ntohs(reinterpret_cast<sockaddr_in6*>(&addr)->sin6_port);
    }
    port_out = std::to_string(port);
    return true;
}

// ---------------------------------------------------------------- modes

int mode_info() {
    std::printf("program: spancom-tlstrial (%s)\n", spancom::version::full().c_str());
    std::printf("os: %s\n", os_version().c_str());
    std::printf("tls library: %s\n", MBEDTLS_VERSION_STRING_FULL);
    std::printf("threading: %s\n", threading_state());
    unsigned char r[32];
    const psa_status_t st = psa_generate_random(r, sizeof(r));
    std::printf("random source: %s\n", st == PSA_SUCCESS ? "ok" : "FAILED");
    Identity id;
    const bool ok = st == PSA_SUCCESS && make_identity("info", id);
    std::printf("key and certificate: %s\n", ok ? "ok" : "FAILED");
    std::printf("RESULT: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

// PLT-008: can Windows on this system verify the code signature? Uses the
// system's own WinVerifyTrust, with no revocation check and no network.
int mode_verify_signature(const Options& o) {
    std::wstring path;
    if (!o.file.empty()) {
        path.assign(o.file.begin(), o.file.end());
    } else {
        std::vector<wchar_t> buf(MAX_PATH * 4);
        const DWORD n = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0 || n >= buf.size()) {
            std::printf("cannot read own path\nRESULT: FAIL\n");
            return 1;
        }
        path.assign(buf.data(), n);
    }
    WINTRUST_FILE_INFO file;
    std::memset(&file, 0, sizeof(file));
    file.cbStruct = sizeof(file);
    file.pcwszFilePath = path.c_str();
    WINTRUST_DATA data;
    std::memset(&data, 0, sizeof(data));
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &file;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG st = ::WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    ::WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);

    const char* meaning = "other error";
    const char* result = "FAIL";
    int rc = 1;
    switch (static_cast<HRESULT>(st)) {
    case S_OK:
        meaning = "signature valid and trusted";
        result = "SIGNED-TRUSTED";
        rc = 0;
        break;
    case CERT_E_UNTRUSTEDROOT:
        meaning = "signature and file hash verified; the signing root is not trusted on this "
                  "machine (expected with the test certificate unless it was imported)";
        result = "SIGNED-UNTRUSTED-ROOT";
        rc = 0;
        break;
    case CERT_E_CHAINING:
        meaning = "signature present; certificate chain could not be built";
        result = "SIGNED-NO-CHAIN";
        break;
    case TRUST_E_NOSIGNATURE:
        meaning = "file is not signed (or the signature type is not understood)";
        result = "NOT-SIGNED";
        break;
    case TRUST_E_BAD_DIGEST:
        meaning = "file hash does not match the signature (file changed, or hash not supported)";
        result = "BAD-DIGEST";
        break;
    case NTE_BAD_ALGID:
        meaning = "signature algorithm not supported by this Windows (for example SHA-256)";
        result = "ALGORITHM-NOT-SUPPORTED";
        break;
    case TRUST_E_SUBJECT_FORM_UNKNOWN:
        meaning = "file form not understood by this Windows";
        result = "FORM-UNKNOWN";
        break;
    default:
        break;
    }
    std::printf("os: %s\n", os_version().c_str());
    std::printf("WinVerifyTrust: 0x%08lX (%s)\n", static_cast<unsigned long>(st), meaning);
    std::printf("RESULT: %s\n", result);
    return rc;
}

int mode_selftest(const Options& o) {
    Identity server_id;
    Identity client_id;
    if (!make_identity("trial-server", server_id) || !make_identity("trial-client", client_id)) {
        std::printf("RESULT: FAIL (identity)\n");
        return 1;
    }
    std::printf("server fingerprint: %s\n", server_id.fpr.c_str());
    std::printf("client fingerprint: %s\n", client_id.fpr.c_str());

    Net listener;
    std::string port;
    if (!listen_loopback(listener, port, std::string())) {
        std::printf("RESULT: FAIL (listen)\n");
        return 1;
    }

    Outcome server_r;
    PinCheck server_pin;
    server_pin.expected = client_id.fpr;
    std::atomic<bool> server_done(false);
    std::thread server([&]() {
        Net conn;
        int ret = mbedtls_net_accept(&listener.ctx, &conn.ctx, nullptr, 0, nullptr);
        if (ret != 0) {
            server_r.error = ret;
        } else {
            serve_one(conn, o, server_id, server_r, server_pin);
        }
        server_done = true;
    });

    Outcome client_r;
    PinCheck client_pin;
    bool raw_refused = false;
    Net conn;
    int ret = mbedtls_net_connect(&conn.ctx, "127.0.0.1", port.c_str(), MBEDTLS_NET_PROTO_TCP);
    if (ret != 0) {
        std::printf("connect failed: %s\n", mbed_error(ret).c_str());
    } else if (!o.raw_hello.empty()) {
        const std::vector<unsigned char> hello = raw_hello(o.raw_hello);
        if (hello.empty()) {
            std::printf("unknown --raw-hello %s\n", o.raw_hello.c_str());
        } else {
            mbedtls_net_send(&conn.ctx, hello.data(), hello.size());
            unsigned char reply[512];
            const int n = mbedtls_net_recv_timeout(&conn.ctx, reply, sizeof(reply),
                                                   kReadTimeoutMs);
            if (n >= 7 && reply[0] == 0x15) {
                std::printf("raw client: alert received, level %u description %u\n",
                            reply[5], reply[6]);
                raw_refused = true;
            } else if (n == 0 || n == MBEDTLS_ERR_NET_CONN_RESET) {
                std::printf("raw client: connection closed by the server\n");
                raw_refused = true;
            } else if (n > 0) {
                std::printf("raw client: unexpected reply, record type %u\n", reply[0]);
            } else {
                std::printf("raw client: receive error %s\n", mbed_error(n).c_str());
            }
        }
        mbedtls_net_close(&conn.ctx);
    } else {
        client_pin.expected = o.client_wrong_pin ? std::string(64, '0') : server_id.fpr;
        run_client(conn, o, o.client_no_cert ? nullptr : &client_id, client_id, client_r,
                   client_pin);
        mbedtls_net_close(&conn.ctx);
    }
    server.join();

    if (o.raw_hello.empty()) {
        print_outcome("client", client_r, client_pin);
    }
    print_outcome("server", server_r, server_pin);

    std::string outcome;
    if (o.raw_hello.empty()) {
        const bool pass = client_r.handshake_ok && server_r.handshake_ok && client_r.data_ok &&
                          server_r.data_ok && suite_permitted(client_r.suite.c_str()) &&
                          (o.tls.empty() || client_r.version == "TLSv" + o.tls);
        // A refusal counts only when the side that had to refuse did so for
        // the reason under test, after seeing the real peer certificate.
        bool refused = false;
        if (o.client_wrong_pin) {
            refused = !client_r.handshake_ok &&
                      client_r.error == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED &&
                      client_pin.seen == server_id.fpr;
        } else if (o.client_no_cert) {
            refused = !server_r.handshake_ok &&
                      server_r.error == MBEDTLS_ERR_SSL_NO_CLIENT_CERTIFICATE &&
                      client_pin.seen == server_id.fpr;
        }
        outcome = pass ? "pass" : (refused ? "refused" : "fail");
    } else {
        // tls11: refused for the protocol version; rsa-kx and ecdhe-cbc:
        // refused because no permitted suite is shared.
        const int want = o.raw_hello == "tls11" ? MBEDTLS_ERR_SSL_BAD_PROTOCOL_VERSION
                                                : MBEDTLS_ERR_SSL_HANDSHAKE_FAILURE;
        outcome = (!server_r.handshake_ok && raw_refused && server_r.error == want)
                      ? "refused"
                      : "fail";
    }
    std::printf("RESULT: %s (expected %s)\n", outcome.c_str(), o.expect.c_str());
    return outcome == o.expect ? 0 : 1;
}

// One complete loop-back handshake with data echo between the two given
// identities. Returns true on success; otherwise *why says what failed.
bool one_handshake(const Options& o, Identity& server_id, Identity& client_id,
                   std::string* why) {
    Net listener;
    std::string port;
    if (!listen_loopback(listener, port, std::string())) {
        *why = "listen failed";
        return false;
    }
    Outcome server_r;
    PinCheck server_pin;
    server_pin.expected = client_id.fpr;
    std::thread server([&]() {
        Net conn;
        const int ret = mbedtls_net_accept(&listener.ctx, &conn.ctx, nullptr, 0, nullptr);
        if (ret != 0) {
            server_r.error = ret;
        } else {
            serve_one(conn, o, server_id, server_r, server_pin);
        }
    });
    Outcome client_r;
    PinCheck client_pin;
    client_pin.expected = server_id.fpr;
    Net conn;
    const int ret = mbedtls_net_connect(&conn.ctx, "127.0.0.1", port.c_str(), MBEDTLS_NET_PROTO_TCP);
    if (ret == 0) {
        run_client(conn, o, &client_id, client_id, client_r, client_pin);
        mbedtls_net_close(&conn.ctx);
    } else {
        client_r.error = ret;
    }
    server.join();
    const bool ok = client_r.handshake_ok && server_r.handshake_ok && client_r.data_ok &&
                    server_r.data_ok && suite_permitted(client_r.suite.c_str());
    if (!ok) {
        *why = "client " + mbed_error(client_r.error) + ", server " + mbed_error(server_r.error);
    }
    return ok;
}

// Several handshakes at the same time, repeatedly: the crypto library must be
// safe when connections on different threads use it together (the product
// runs one protocol thread per link).
int mode_stress(const Options& o) {
    Identity server_id;
    Identity client_id;
    if (!make_identity("trial-server", server_id) || !make_identity("trial-client", client_id)) {
        std::printf("RESULT: FAIL (identity)\n");
        return 1;
    }
    std::printf("threading: %s\n", threading_state());
    std::printf("%u parallel pairs x %u handshakes\n", o.pairs, o.rounds);
    std::atomic<unsigned> failures(0);
    std::atomic<unsigned> done(0);
    std::mutex first_mutex;
    std::string first_failure;
    std::vector<std::thread> pairs;
    for (unsigned p = 0; p < o.pairs; ++p) {
        pairs.push_back(std::thread([&]() {
            for (unsigned r = 0; r < o.rounds; ++r) {
                std::string why;
                if (!one_handshake(o, server_id, client_id, &why)) {
                    ++failures;
                    std::lock_guard<std::mutex> lock(first_mutex);
                    if (first_failure.empty()) {
                        first_failure = why;
                    }
                }
                ++done;
            }
        }));
    }
    for (std::thread& t : pairs) {
        t.join();
    }
    std::printf("handshakes: %u, failed: %u\n", done.load(), failures.load());
    if (!first_failure.empty()) {
        std::printf("first failure: %s\n", first_failure.c_str());
    }
    const bool ok = failures == 0 && done == o.pairs * o.rounds;
    std::printf("RESULT: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

int mode_server(const Options& o) {
    if (o.port.empty()) {
        std::printf("server needs --port\n");
        return 2;
    }
    Identity id;
    if (!make_identity("trial-server", id)) {
        std::printf("RESULT: FAIL (identity)\n");
        return 1;
    }
    std::printf("os: %s\n", os_version().c_str());
    std::printf("server fingerprint: %s\n", id.fpr.c_str());
    std::printf("give this fingerprint to the client with --pin\n");
    Net listener;
    std::string port;
    int ret = mbedtls_net_bind(&listener.ctx, nullptr, o.port.c_str(), MBEDTLS_NET_PROTO_TCP);
    if (ret != 0) {
        std::printf("bind failed: %s\nRESULT: FAIL\n", mbed_error(ret).c_str());
        return 1;
    }
    std::printf("listening on port %s; waiting for one client\n", o.port.c_str());
    std::fflush(stdout);
    Net conn;
    ret = mbedtls_net_accept(&listener.ctx, &conn.ctx, nullptr, 0, nullptr);
    if (ret != 0) {
        std::printf("accept failed: %s\nRESULT: FAIL\n", mbed_error(ret).c_str());
        return 1;
    }
    Outcome r;
    PinCheck pin;
    pin.expected = "*";  // the trial server accepts any client certificate but requires one
    serve_one(conn, o, id, r, pin);
    print_outcome("server", r, pin);
    const bool ok = r.handshake_ok && r.data_ok && suite_permitted(r.suite.c_str());
    std::printf("RESULT: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

int mode_client(const Options& o) {
    if (o.port.empty() || o.pin.empty()) {
        std::printf("client needs --host, --port and --pin\n");
        return 2;
    }
    Identity id;
    if (!make_identity("trial-client", id)) {
        std::printf("RESULT: FAIL (identity)\n");
        return 1;
    }
    std::printf("os: %s\n", os_version().c_str());
    std::printf("client fingerprint: %s\n", id.fpr.c_str());
    Net conn;
    int ret = mbedtls_net_connect(&conn.ctx, o.host.c_str(), o.port.c_str(),
                                  MBEDTLS_NET_PROTO_TCP);
    if (ret != 0) {
        std::printf("connect failed: %s\nRESULT: FAIL\n", mbed_error(ret).c_str());
        return 1;
    }
    Outcome r;
    PinCheck pin;
    pin.expected = o.pin;
    run_client(conn, o, &id, id, r, pin);
    print_outcome("client", r, pin);
    const bool ok = r.handshake_ok && r.data_ok && suite_permitted(r.suite.c_str());
    std::printf("RESULT: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

bool parse(int argc, char** argv, Options& o) {
    if (argc < 2) {
        return false;
    }
    o.mode = argv[1];
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (o.mode == "verify-signature" && o.file.empty() && a.compare(0, 2, "--") != 0) {
            o.file = a;
            continue;
        }
        const bool has_value = i + 1 < argc;
        if (a == "--expect" && has_value) {
            o.expect = argv[++i];
        } else if (a == "--tls" && has_value) {
            o.tls = argv[++i];
        } else if (a == "--raw-hello" && has_value) {
            o.raw_hello = argv[++i];
        } else if (a == "--host" && has_value) {
            o.host = argv[++i];
        } else if (a == "--port" && has_value) {
            o.port = argv[++i];
        } else if (a == "--pin" && has_value) {
            o.pin = argv[++i];
        } else if (a == "--pairs" && has_value) {
            o.pairs = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 10));
        } else if (a == "--rounds" && has_value) {
            o.rounds = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 10));
        } else if (a == "--client-wrong-pin") {
            o.client_wrong_pin = true;
        } else if (a == "--client-no-cert") {
            o.client_no_cert = true;
        } else {
            std::printf("unknown or incomplete option: %s\n", a.c_str());
            return false;
        }
    }
    if (!o.tls.empty() && o.tls != "1.2" && o.tls != "1.3") {
        std::printf("--tls must be 1.2 or 1.3\n");
        return false;
    }
    if (o.pairs < 1 || o.pairs > 16 || o.rounds < 1 || o.rounds > 10000) {
        std::printf("--pairs must be 1 to 16 and --rounds 1 to 10000\n");
        return false;
    }
    if (o.expect != "pass" && o.expect != "refused") {
        std::printf("--expect must be pass or refused\n");
        return false;
    }
    return true;
}

void usage() {
    std::printf(
        "usage:\n"
        "  spancom-tlstrial info\n"
        "  spancom-tlstrial selftest [--expect pass|refused] [--tls 1.2|1.3]\n"
        "                   [--raw-hello tls11|rsa-kx|ecdhe-cbc]\n"
        "                   [--client-wrong-pin] [--client-no-cert]\n"
        "  spancom-tlstrial stress [--pairs P] [--rounds N] [--tls 1.2|1.3]\n"
        "  spancom-tlstrial server --port N [--tls 1.2|1.3]\n"
        "  spancom-tlstrial client --host H --port N --pin FINGERPRINT [--tls 1.2|1.3]\n"
        "  spancom-tlstrial verify-signature [FILE]\n");
}

// Ends the process if a run takes longer than the limit, so that the trial
// can never hang a lab machine or a test run.
void start_watchdog(unsigned seconds) {
    std::thread([seconds]() {
        std::this_thread::sleep_for(std::chrono::seconds(seconds));
        std::printf("RESULT: FAIL (no outcome after %u s; watchdog ended the run)\n", seconds);
        std::fflush(stdout);
        std::_Exit(3);
    }).detach();
}

}  // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Options o;
    if (!parse(argc, argv, o)) {
        usage();
        return 2;
    }
    // A server waits for a person to start the client; allow ten minutes.
    start_watchdog(o.mode == "server" ? 600u : (o.mode == "stress" ? 300u : 90u));
    WSADATA wsa;
    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::printf("WSAStartup failed\nRESULT: FAIL\n");
        return 1;
    }
    spancom_tls_threading_init();  // before any other Mbed TLS call
    if (psa_crypto_init() != PSA_SUCCESS) {
        std::printf("psa_crypto_init failed (random source?)\nRESULT: FAIL\n");
        return 1;
    }
    int rc = 2;
    if (o.mode == "info") {
        rc = mode_info();
    } else if (o.mode == "selftest") {
        rc = mode_selftest(o);
    } else if (o.mode == "stress") {
        rc = mode_stress(o);
    } else if (o.mode == "server") {
        rc = mode_server(o);
    } else if (o.mode == "client") {
        rc = mode_client(o);
    } else if (o.mode == "verify-signature") {
        rc = mode_verify_signature(o);
    } else {
        usage();
    }
    mbedtls_psa_crypto_free();
    spancom_tls_threading_free();
    ::WSACleanup();
    return rc;
}
