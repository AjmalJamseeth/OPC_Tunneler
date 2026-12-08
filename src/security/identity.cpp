#include "security/identity.h"

#include <windows.h>

#include <cstdio>

#include "core/config_store.h"
#include "core/text.h"
#include "mbedtls/pk.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"
#include "security/crypto.h"
#include "security/secret_store.h"

namespace spancom {
namespace security {

namespace {

const std::size_t kMaxCertificateBytes = 16u * 1024u;

std::string mbed_error(int code) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "-0x%04X", static_cast<unsigned>(-code));
    return buf;
}

// Characters kept in the certificate subject; others become '-'.
std::string subject_name(const std::string& name) {
    std::string out;
    for (char c : name.substr(0, 64)) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        out += ok ? c : '-';
    }
    return out.empty() ? std::string("node") : out;
}

// "YYYYMMDDhhmmss" in UTC, offset by a number of days.
std::string utc_stamp(int days_offset) {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER t;
    t.LowPart = ft.dwLowDateTime;
    t.HighPart = ft.dwHighDateTime;
    const long long day = 864000000000LL;  // 100 ns units per day
    t.QuadPart = static_cast<unsigned long long>(static_cast<long long>(t.QuadPart) +
                                                 days_offset * day);
    ft.dwLowDateTime = t.LowPart;
    ft.dwHighDateTime = t.HighPart;
    SYSTEMTIME st;
    FileTimeToSystemTime(&ft, &st);
    char buf[16];
    std::snprintf(buf, sizeof buf, "%04u%02u%02u%02u%02u%02u", st.wYear, st.wMonth, st.wDay,
                  st.wHour, st.wMinute, st.wSecond);
    return buf;
}

// Wipes a buffer that held key material.
void wipe(std::string* s) {
    if (!s->empty()) {
        SecureZeroMemory(&(*s)[0], s->size());
    }
    s->clear();
}

}  // namespace

void NodeIdentity::PkDeleter::operator()(mbedtls_pk_context* p) const {
    mbedtls_pk_free(p);
    delete p;
}

void NodeIdentity::CrtDeleter::operator()(mbedtls_x509_crt* p) const {
    mbedtls_x509_crt_free(p);
    delete p;
}

NodeIdentity::NodeIdentity() {
    key_.reset(new mbedtls_pk_context);
    mbedtls_pk_init(key_.get());
    cert_.reset(new mbedtls_x509_crt);
    mbedtls_x509_crt_init(cert_.get());
}

NodeIdentity::~NodeIdentity() = default;

Result<std::shared_ptr<NodeIdentity>> NodeIdentity::create(const std::string& name) {
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attr, 256);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_EXPORT | PSA_KEY_USAGE_SIGN_HASH |
                                       PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attr, PSA_ALG_ECDSA(PSA_ALG_ANY_HASH));
    mbedtls_svc_key_id_t key_id = MBEDTLS_SVC_KEY_ID_INIT;
    const psa_status_t st = psa_generate_key(&attr, &key_id);
    if (st != PSA_SUCCESS) {
        return Error(ErrorCode::internal, "key generation failed (PSA status " +
                                              std::to_string(st) + ")");
    }
    std::shared_ptr<NodeIdentity> tmp(new NodeIdentity);
    int ret = mbedtls_pk_copy_from_psa(key_id, tmp->key_.get());
    psa_destroy_key(key_id);
    if (ret != 0) {
        return Error(ErrorCode::internal, "key copy failed (" + mbed_error(ret) + ")");
    }

    unsigned char serial[16];
    const Error serial_error = random_bytes(serial, sizeof serial);
    if (!serial_error.ok()) {
        return serial_error;  // never a predictable serial (review R-14)
    }
    mbedtls_x509write_cert w;
    mbedtls_x509write_crt_init(&w);
    const std::string subject =
        "CN=" + subject_name(name) + ",OU=node,O=SpanCOM OPC Tunneler";
    serial[0] = static_cast<unsigned char>((serial[0] & 0x7F) | 0x01);  // positive, non-zero
    mbedtls_x509write_crt_set_version(&w, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&w, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&w, tmp->key_.get());
    mbedtls_x509write_crt_set_issuer_key(&w, tmp->key_.get());
    ret = mbedtls_x509write_crt_set_subject_name(&w, subject.c_str());
    if (ret == 0) ret = mbedtls_x509write_crt_set_issuer_name(&w, subject.c_str());
    if (ret == 0) ret = mbedtls_x509write_crt_set_serial_raw(&w, serial, sizeof serial);
    // Valid from yesterday (clock differences) for 20 years. Validity is not
    // what grants trust: the paired node pins the fingerprint.
    if (ret == 0) {
        ret = mbedtls_x509write_crt_set_validity(&w, utc_stamp(-1).c_str(),
                                                 utc_stamp(20 * 365).c_str());
    }
    std::vector<unsigned char> der(4096);
    int len = 0;
    if (ret == 0) {
        len = mbedtls_x509write_crt_der(&w, der.data(), der.size());
        ret = len < 0 ? len : 0;
    }
    mbedtls_x509write_crt_free(&w);
    if (ret != 0) {
        return Error(ErrorCode::internal, "certificate creation failed (" + mbed_error(ret) + ")");
    }
    // The DER is written at the end of the buffer.
    tmp->cert_der_.assign(der.end() - len, der.end());
    ret = mbedtls_x509_crt_parse_der(tmp->cert_.get(), tmp->cert_der_.data(),
                                     tmp->cert_der_.size());
    if (ret != 0) {
        return Error(ErrorCode::internal, "certificate check failed (" + mbed_error(ret) + ")");
    }
    tmp->fingerprint_ = sha256_hex(tmp->cert_der_.data(), tmp->cert_der_.size());
    if (tmp->fingerprint_.empty()) {
        return Error(ErrorCode::internal, "fingerprint calculation failed");
    }
    return tmp;
}

Result<std::shared_ptr<NodeIdentity>> NodeIdentity::from_parts(
    const std::string& key_der, const std::vector<unsigned char>& cert) {
    std::shared_ptr<NodeIdentity> id(new NodeIdentity);
    int ret = mbedtls_pk_parse_key(id->key_.get(),
                                   reinterpret_cast<const unsigned char*>(key_der.data()),
                                   key_der.size(), nullptr, 0);
    if (ret != 0) {
        return Error(ErrorCode::validation_error, "the node key cannot be read (" +
                                                      mbed_error(ret) + ")");
    }
    id->cert_der_ = cert;
    ret = mbedtls_x509_crt_parse_der(id->cert_.get(), id->cert_der_.data(), id->cert_der_.size());
    if (ret != 0) {
        return Error(ErrorCode::validation_error, "the node certificate cannot be read (" +
                                                      mbed_error(ret) + ")");
    }
    ret = mbedtls_pk_check_pair(&id->cert_->pk, id->key_.get());
    if (ret != 0) {
        return Error(ErrorCode::validation_error,
                     "the node certificate does not belong to the node key (" + mbed_error(ret) +
                         ")");
    }
    id->fingerprint_ = sha256_hex(id->cert_der_.data(), id->cert_der_.size());
    return id;
}

Result<std::shared_ptr<NodeIdentity>> NodeIdentity::load(const std::wstring& folder) {
    Result<std::string> cert = config::read_file(folder + L"\\node.crt", kMaxCertificateBytes);
    if (!cert.ok()) {
        return cert.error();
    }
    Result<std::string> key = read_secret_file(folder + L"\\node.key");
    if (!key.ok()) {
        return key.error();
    }
    const std::vector<unsigned char> cert_der(cert.value().begin(), cert.value().end());
    Result<std::shared_ptr<NodeIdentity>> id = from_parts(key.value(), cert_der);
    wipe(&key.value());
    if (!id.ok()) {
        return Error(id.error().code(), to_utf8(folder) + ": " + id.error().message());
    }
    return id;
}

Error NodeIdentity::save(const std::wstring& folder, const std::string& reader_sid) const {
    std::vector<unsigned char> buf(1024);
    const int len = mbedtls_pk_write_key_der(key_.get(), buf.data(), buf.size());
    if (len <= 0) {
        return Error(ErrorCode::internal, "the node key cannot be written (" + mbed_error(len) +
                                              ")");
    }
    std::string key_der(reinterpret_cast<const char*>(buf.data() + buf.size() - len),
                        static_cast<std::size_t>(len));
    SecureZeroMemory(buf.data(), buf.size());
    const Error e = write_secret_file(folder + L"\\node.key", key_der, reader_sid);
    wipe(&key_der);
    if (!e.ok()) {
        return e;
    }
    return config::write_file_atomic(folder + L"\\node.crt",
                                     std::string(cert_der_.begin(), cert_der_.end()),
                                     std::wstring());
}

std::string NodeIdentity::subject() const {
    char buf[512];
    const int n = mbedtls_x509_dn_gets(buf, sizeof buf, &cert_->subject);
    return n > 0 ? std::string(buf, static_cast<std::size_t>(n)) : std::string();
}

}  // namespace security
}  // namespace spancom
