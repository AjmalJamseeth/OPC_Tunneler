// spancom-licence-tool (WP-5.1, ADR-0044): makes a signing key and signs
// licence files. Built with the tests; never installed. The owner runs it on
// his own computer with his private key, which never enters the repository.
//
//   spancom-licence-tool keygen <key file>
//   spancom-licence-tool sign --key <key file> --out <licence file> --id <id>
//       --licensee <name> --features DA[,HDA,...] --nodes <fp>[,<fp>...]
//       --expires YYYY-MM-DD|never [--issued YYYY-MM-DD]
//   spancom-licence-tool check --key <key file> --node <fp> <licence file>
//
// A key file holds two lines, "private: <64 hex>" and "public: <130 hex>".
#include <windows.h>

#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "core/config_store.h"
#include "core/text.h"
#include "licence/licence.h"
#include "security/crypto.h"

namespace lic = spancom::licence;

namespace {

int usage() {
    std::printf(
        "usage:\n"
        "  spancom-licence-tool keygen <key file>\n"
        "  spancom-licence-tool sign --key <key file> --out <licence file> --id <id> --licensee <name>\n"
        "      --features DA[,HDA,AE,REDUNDANCY,ONE-WAY,UA] --nodes <fingerprint>[,<fingerprint>...]\n"
        "      --expires YYYY-MM-DD|never [--issued YYYY-MM-DD]\n"
        "  spancom-licence-tool check --key <key file> --node <fingerprint> <licence file>\n");
    return 2;
}

// "private" and "public" from a key file.
bool read_key_file(const std::wstring& path, std::string* priv, std::string* pub) {
    spancom::Result<std::string> text = spancom::config::read_file(path, 4096);
    if (!text.ok()) {
        std::printf("cannot read the key file: %s\n", text.error().to_string().c_str());
        return false;
    }
    std::size_t pos = 0;
    const std::string& t = text.value();
    while (pos < t.size()) {
        std::size_t end = t.find('\n', pos);
        if (end == std::string::npos) end = t.size();
        std::string line = t.substr(pos, end - pos);
        pos = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.compare(0, 9, "private: ") == 0) *priv = line.substr(9);
        if (line.compare(0, 8, "public: ") == 0) *pub = line.substr(8);
    }
    if (pub->empty()) {
        std::printf("the key file has no \"public:\" line\n");
        return false;
    }
    return true;
}

std::vector<std::string> split_list(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s + ",") {
        if (c == ',') {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else if (c != ' ') {
            cur += c;
        }
    }
    return out;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    spancom::security::CryptoScope crypto;
    if (!crypto.status().ok()) {
        std::printf("%s\n", crypto.status().to_string().c_str());
        return 1;
    }
    if (argc < 2) return usage();
    const std::wstring cmd = argv[1];
    std::map<std::wstring, std::wstring> opt;
    std::vector<std::wstring> rest;
    for (int i = 2; i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a.size() > 2 && a[0] == L'-' && a[1] == L'-' && i + 1 < argc) {
            opt[a] = argv[++i];
        } else {
            rest.push_back(a);
        }
    }
    if (cmd == L"keygen" && rest.size() == 1) {
        spancom::Result<lic::KeyPair> k = lic::generate_key();
        if (!k.ok()) {
            std::printf("%s\n", k.error().to_string().c_str());
            return 1;
        }
        const std::string text = "SpanCOM licence signing key. Keep the private line secret.\nprivate: " +
                                 k.value().private_hex + "\npublic: " + k.value().public_hex + "\n";
        const spancom::Error e = spancom::config::write_file_atomic(rest[0], text, std::wstring());
        if (!e.ok()) {
            std::printf("%s\n", e.to_string().c_str());
            return 1;
        }
        std::printf("public key (for SPANCOM_LICENCE_PUBLIC_KEY):\n%s\n", k.value().public_hex.c_str());
        return 0;
    }
    if (cmd == L"sign" && rest.empty()) {
        for (const wchar_t* need : {L"--key", L"--out", L"--id", L"--licensee", L"--features", L"--nodes", L"--expires"}) {
            if (opt.find(need) == opt.end()) return usage();
        }
        std::string priv, pub;
        if (!read_key_file(opt[L"--key"], &priv, &pub) || priv.empty()) {
            if (priv.empty()) std::printf("the key file has no \"private:\" line\n");
            return 1;
        }
        lic::Licence l;
        l.id = spancom::to_utf8(opt[L"--id"]);
        l.licensee = spancom::to_utf8(opt[L"--licensee"]);
        l.features = lic::parse_features(spancom::to_utf8(opt[L"--features"]), &l.unknown_features);
        l.nodes = split_list(spancom::to_utf8(opt[L"--nodes"]));
        l.issued = opt.count(L"--issued") ? spancom::to_utf8(opt[L"--issued"]) : lic::today_utc();
        const std::string exp = spancom::to_utf8(opt[L"--expires"]);
        l.expires = exp == "never" ? std::string() : exp;
        spancom::Result<std::string> file = lic::sign(lic::body_text(l), priv);
        if (!file.ok()) {
            std::printf("%s\n", file.error().to_string().c_str());
            return 1;
        }
        // Read back before writing: a licence the product would refuse is
        // never handed out.
        spancom::Result<lic::Licence> back = lic::read(file.value(), pub);
        if (!back.ok()) {
            std::printf("the signed licence does not read back: %s\n", back.error().message().c_str());
            return 1;
        }
        const spancom::Error e = spancom::config::write_file_atomic(opt[L"--out"], file.value(), std::wstring());
        if (!e.ok()) {
            std::printf("%s\n", e.to_string().c_str());
            return 1;
        }
        std::printf("%s", file.value().c_str());
        return 0;
    }
    if (cmd == L"check" && rest.size() == 1 && opt.count(L"--key") && opt.count(L"--node")) {
        std::string priv, pub;
        if (!read_key_file(opt[L"--key"], &priv, &pub)) return 1;
        const lic::NodeLicence n =
            lic::check_node(rest[0], spancom::to_utf8(opt[L"--node"]), lic::today_utc(), pub);
        for (const std::string& line : lic::show_lines(n)) std::printf("%s\n", line.c_str());
        return n.valid ? 0 : 1;
    }
    return usage();
}
