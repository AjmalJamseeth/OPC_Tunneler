// Helpers for the service-host tests (WP-2.11): data roots with a ready
// configuration and identity, a free port, and reading the status file.
#pragma once

#include <winsock2.h>
#include <windows.h>
#include <shellapi.h>

#include <cstdio>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/config_store.h"
#include "core/json.h"
#include "core/text.h"
#include "licence/licence.h"
#include "security/identity.h"
#include "security/secret_store.h"
#include "test_files.h"

namespace spancom {
namespace test {

// A data root under %TEMP%, deleted with everything in it afterwards.
class DataRoot {
public:
    DataRoot() {
        wchar_t base[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, base);
        path_ = std::wstring(base) + L"spancom-host-" + std::to_wstring(GetCurrentProcessId()) +
                L"-" + std::to_wstring(GetTickCount64()) + L"-" +
                std::to_wstring(counter()++);
        CreateDirectoryW(path_.c_str(), nullptr);
        CreateDirectoryW((path_ + L"\\identity").c_str(), nullptr);
    }
    ~DataRoot() {
        // Recursive delete; the path list must end with two zero characters.
        std::wstring from = path_;
        from.push_back(L'\0');
        SHFILEOPSTRUCTW op = {};
        op.wFunc = FO_DELETE;
        op.pFrom = from.c_str();
        op.fFlags = FOF_NO_UI;
        SHFileOperationW(&op);
    }
    DataRoot(const DataRoot&) = delete;
    DataRoot& operator=(const DataRoot&) = delete;
    const std::wstring& path() const { return path_; }

private:
    static int& counter() {
        static int n = 0;
        return n;
    }
    std::wstring path_;
};

// A node's identity, created and saved into its data root before start.
inline std::string make_identity(const DataRoot& root, const char* name) {
    auto id = security::NodeIdentity::create(name);
    auto sid = security::current_account_sid();
    if (!id.ok() || !sid.ok()) {
        return std::string();
    }
    if (!id.value()->save(root.path() + L"\\identity", sid.value()).ok()) {
        return std::string();
    }
    return id.value()->fingerprint();
}

inline bool write_config(const DataRoot& root, const config::Config& c) {
    config::Store store(root.path() + L"\\config.json");
    const Error e = store.save(c);
    if (!e.ok()) {
        std::printf("    configuration refused: %s\n", e.to_string().c_str());
    }
    return e.ok();
}

inline config::Config listen_config(const char* node, std::uint16_t port,
                                    const std::string& peer_fp) {
    config::Config c;
    c.node_name = node;
    c.role = config::Role::server_side;
    config::Link l;
    l.name = "to-client";
    l.mode = config::LinkMode::listen;
    l.allow = std::vector<std::string>{"127.0.0.0/8", "::1"};  // an empty allow-list admits nobody
    l.address = "127.0.0.1";
    l.port = port;
    l.peer_fingerprint = peer_fp;
    l.keepalive_ms = 500;
    c.links.push_back(l);
    return c;
}

inline config::Config dial_config(const char* node, std::uint16_t port,
                                  const std::string& peer_fp) {
    config::Config c;
    c.node_name = node;
    c.role = config::Role::client_side;
    config::Link l;
    l.name = "to-server";
    l.mode = config::LinkMode::dial;
    l.address = "127.0.0.1";
    l.port = port;
    l.peer_fingerprint = peer_fp;
    l.keepalive_ms = 500;
    l.reconnect.first_ms = 500;
    l.reconnect.max_ms = 5000;
    c.links.push_back(l);
    return c;
}

// A port that was free a moment ago.
inline std::uint16_t free_port() {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a);
    int len = sizeof a;
    getsockname(s, reinterpret_cast<sockaddr*>(&a), &len);
    closesocket(s);
    return ntohs(a.sin_port);
}

// A licence for the given nodes, signed with the test key (WP-5.1); empty
// when the build trusts another key (then a test has nothing to check).
inline std::string test_licence(const std::vector<std::string>& nodes, const char* features = "DA",
                                const char* expires = "2099-12-31", const char* issued = "2026-12-01") {
    namespace lic = spancom::licence;
    const std::string key = read_all(SPANCOM_TEST_LICENCE_KEY_FILE);
    const std::size_t p = key.find("private: ");
    if (p == std::string::npos || !lic::product_key_is_test_key()) return std::string();
    lic::Licence l;
    l.id = "L-TEST-1";
    l.licensee = "Example plant";
    l.features = lic::parse_features(features, &l.unknown_features);
    l.nodes = nodes;
    l.issued = issued;
    l.expires = expires;
    spancom::Result<std::string> f = lic::sign(lic::body_text(l), key.substr(p + 9, 64));
    return f.ok() ? f.value() : std::string();
}

// A field of the status file: "state" of the document, or "links.0.state".
inline std::string status_field(const DataRoot& root, const std::string& field) {
    const std::string text = read_all(root.path() + L"\\data\\status.json");
    json::Value doc;
    json::ParseError pe;
    if (text.empty() || !json::parse(text, &doc, &pe)) {
        return std::string();
    }
    const json::Value* v = &doc;
    std::string rest = field;
    while (v != nullptr && !rest.empty()) {
        const std::size_t dot = rest.find('.');
        const std::string part = rest.substr(0, dot);
        rest = dot == std::string::npos ? std::string() : rest.substr(dot + 1);
        if (v->is_object()) {
            v = v->find(part);
        } else if (!part.empty() && part[0] >= '0' && part[0] <= '9') {
            const std::size_t i = static_cast<std::size_t>(std::stoul(part));
            v = i < v->elements().size() ? &v->elements()[i] : nullptr;
        } else {
            v = nullptr;
        }
    }
    if (v == nullptr) {
        return std::string();
    }
    return v->is_string() ? v->as_string() : json::write(*v);
}

}  // namespace test
}  // namespace spancom
