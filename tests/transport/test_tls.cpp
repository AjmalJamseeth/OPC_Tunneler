// WP-1.3: TLS session on the transport (SEC-001; TC-201 (b), TC-202) and the
// pinning of peer certificates.
#include "transport_test_util.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "security/crypto.h"
#include "security/identity.h"
#include "testrunner.h"
#include "transport/tls.h"

using spancom::Error;
using spancom::ErrorCode;
using spancom::test::Net;
using spancom::test::wait_for;
namespace transport = spancom::transport;
namespace security = spancom::security;

namespace {

std::shared_ptr<const security::NodeIdentity> make_identity(const char* name) {
    auto r = security::NodeIdentity::create(name);
    if (!r.ok()) {
        std::printf("    identity: %s\n", r.error().to_string().c_str());
        return nullptr;
    }
    return r.take();
}

std::shared_ptr<transport::TlsContext> make_context(
    transport::TlsRole role, std::shared_ptr<const security::NodeIdentity> id,
    transport::TlsVersions v = transport::TlsVersions::both) {
    auto r = transport::TlsContext::create(role, id, v);
    if (!r.ok()) {
        std::printf("    context: %s\n", r.error().to_string().c_str());
        return nullptr;
    }
    return r.take();
}

// What one side of a session saw.
struct Side {
    std::mutex m;
    std::string data;
    int established = 0;
    int closed = 0;
    transport::TlsInfo info;
    Error reason;
    std::shared_ptr<transport::TlsSession> session;

    transport::TlsSession::Handlers handlers(bool echo) {
        transport::TlsSession::Handlers h;
        h.on_established = [this](const transport::TlsInfo& i) {
            std::lock_guard<std::mutex> lock(m);
            info = i;
            ++established;
        };
        h.on_data = [this, echo](const std::uint8_t* p, std::size_t n) {
            std::shared_ptr<transport::TlsSession> s;
            {
                std::lock_guard<std::mutex> lock(m);
                data.append(reinterpret_cast<const char*>(p), n);
                s = session;
            }
            if (echo && s) {
                const std::string chunk(reinterpret_cast<const char*>(p), n);
                // The echo side has a large queue; retry briefly if full.
                for (int i = 0; i < 5000; ++i) {
                    const Error e = s->send(chunk);
                    if (e.code() != ErrorCode::too_large) {
                        break;
                    }
                    Sleep(1);
                }
            }
        };
        h.on_closed = [this](const Error& e) {
            std::lock_guard<std::mutex> lock(m);
            ++closed;
            reason = e;
        };
        return h;
    }
    std::size_t size() {
        std::lock_guard<std::mutex> lock(m);
        return data.size();
    }
    int established_count() {
        std::lock_guard<std::mutex> lock(m);
        return established;
    }
    int closed_count() {
        std::lock_guard<std::mutex> lock(m);
        return closed;
    }
    std::string reason_text() {
        std::lock_guard<std::mutex> lock(m);
        return reason.to_string();
    }
};

// A TLS server whose sessions echo; one Side per accepted connection.
struct TlsServer {
    std::shared_ptr<transport::Listener> listener;
    std::shared_ptr<transport::TlsContext> ctx;
    transport::PeerCheck check;
    std::mutex m;
    std::vector<std::unique_ptr<Side>> sides;
    bool echo = true;

    bool start(transport::IoService& io, std::shared_ptr<transport::TlsContext> c,
               transport::PeerCheck pc, std::size_t queue = 64u * 1024u * 1024u) {
        ctx = c;
        check = pc;
        transport::ListenerConfig cfg;
        std::string why_allow;  // an empty allow-list admits nobody
        spancom::net::AllowList::parse(std::vector<std::string>{"127.0.0.0/8", "::1"}, &cfg.allow, &why_allow);
        cfg.limits.send_queue_bytes = queue;
        transport::Listener::Handlers h;
        h.on_accept = [this](std::shared_ptr<transport::Connection> conn) {
            Side* side = nullptr;
            {
                std::lock_guard<std::mutex> lock(m);
                sides.push_back(std::unique_ptr<Side>(new Side));
                side = sides.back().get();
            }
            auto s = transport::TlsSession::create(ctx, conn, check, side->handlers(echo));
            {
                std::lock_guard<std::mutex> lock(side->m);
                side->session = s;
            }
            s->begin();
        };
        h.on_refused = [](const std::string&, const std::string&) {};
        h.on_error = [](const Error&) {};
        auto r = transport::Listener::create(io, cfg, h);
        if (!r.ok()) {
            return false;
        }
        listener = r.take();
        return true;
    }
    Side* side(std::size_t i) {
        std::lock_guard<std::mutex> lock(m);
        return i < sides.size() ? sides[i].get() : nullptr;
    }
    std::size_t count() {
        std::lock_guard<std::mutex> lock(m);
        return sides.size();
    }
    // Aborts every session and waits for their closed events: the events can
    // arrive after abort() returns, and they refer to the Side objects.
    void stop() {
        listener->stop();
        std::vector<Side*> all;
        {
            std::lock_guard<std::mutex> lock(m);
            for (auto& s : sides) {
                all.push_back(s.get());
            }
        }
        for (Side* s : all) {
            std::shared_ptr<transport::TlsSession> sess;
            {
                std::lock_guard<std::mutex> l2(s->m);
                sess = s->session;
                s->session.reset();
            }
            if (sess) {
                sess->abort();
            }
        }
        for (Side* s : all) {
            wait_for([s] { return s->closed_count() == 1; });
        }
    }
};

// Connects a client session; returns false if the dial fails.
bool connect_client(transport::IoService& io, std::uint16_t port,
                    std::shared_ptr<transport::TlsContext> ctx, transport::PeerCheck check,
                    Side& side) {
    auto conn = spancom::test::dial(io, "127.0.0.1", port);
    if (!conn) {
        return false;
    }
    auto s = transport::TlsSession::create(ctx, conn, check, side.handlers(false));
    {
        std::lock_guard<std::mutex> lock(side.m);
        side.session = s;
    }
    s->begin();
    return true;
}

std::string pattern(std::size_t n, unsigned seed) {
    std::string s(n, '\0');
    unsigned x = seed;
    for (std::size_t i = 0; i < n; ++i) {
        x = x * 1103515245u + 12345u;
        s[i] = static_cast<char>(x >> 16);
    }
    return s;
}

bool suite_in_policy(const std::string& suite) {
    for (const char* ok :
         {"TLS1-3-AES-256-GCM-SHA384", "TLS1-3-AES-128-GCM-SHA256",
          "TLS1-3-CHACHA20-POLY1305-SHA256", "TLS-ECDHE-ECDSA-WITH-AES-256-GCM-SHA384",
          "TLS-ECDHE-ECDSA-WITH-AES-128-GCM-SHA256",
          "TLS-ECDHE-ECDSA-WITH-CHACHA20-POLY1305-SHA256"}) {
        if (suite == ok) {
            return true;
        }
    }
    return false;
}

void handshake_and_echo(transport::TlsVersions versions, const char* expect_version) {
    Net n;
    auto server_id = make_identity("server");
    auto client_id = make_identity("client");
    CHECK(server_id && client_id);
    if (!server_id || !client_id) {
        return;
    }
    TlsServer server;
    CHECK(server.start(n.io, make_context(transport::TlsRole::server, server_id),
                       transport::pin_fingerprint(client_id->fingerprint())));
    Side client;
    CHECK(connect_client(n.io, server.listener->port(),
                         make_context(transport::TlsRole::client, client_id, versions),
                         transport::pin_fingerprint(server_id->fingerprint()), client));
    CHECK(wait_for([&] { return client.established_count() == 1; }));
    std::printf("    client: %s, %s\n", client.info.version.c_str(), client.info.suite.c_str());
    CHECK(client.info.version == expect_version);
    CHECK(suite_in_policy(client.info.suite));
    CHECK(client.info.peer_fingerprint == server_id->fingerprint());
    CHECK(wait_for([&] { return server.side(0) && server.side(0)->established_count() == 1; }));
    if (server.side(0)) {
        CHECK(server.side(0)->info.peer_fingerprint == client_id->fingerprint());
    }
    const std::string data = pattern(8u * 1024u * 1024u, 3);
    std::size_t sent = 0;
    while (sent < data.size()) {
        const std::size_t chunk = std::min<std::size_t>(256u * 1024u, data.size() - sent);
        const Error e = client.session->send(data.substr(sent, chunk));
        if (e.code() == ErrorCode::too_large) {
            Sleep(1);
            continue;
        }
        CHECK(e.ok());
        if (!e.ok()) {
            break;
        }
        sent += chunk;
    }
    CHECK(wait_for([&] { return client.size() >= data.size(); }, 60000));
    {
        std::lock_guard<std::mutex> lock(client.m);
        CHECK(client.data == data);
    }
    client.session->abort();
    CHECK(wait_for([&] { return client.closed_count() == 1; }));
    server.stop();
}

// Sends raw bytes to a TLS server and returns what came back (up to 4 KiB).
std::string raw_exchange(std::uint16_t port, const std::vector<unsigned char>& bytes) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    std::string got;
    if (connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0) {
        send(s, reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size()), 0);
        DWORD timeout_ms = 5000;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms),
                   sizeof timeout_ms);
        char b[4096];
        for (;;) {
            const int n = recv(s, b, sizeof b, 0);
            if (n <= 0) {
                break;
            }
            got.append(b, static_cast<std::size_t>(n));
        }
    }
    closesocket(s);
    return got;
}

void put16(std::vector<unsigned char>& v, unsigned x) {
    v.push_back(static_cast<unsigned char>((x >> 8) & 0xFF));
    v.push_back(static_cast<unsigned char>(x & 0xFF));
}

// Hand-made ClientHellos (RFC 5246, 7.4.1.2), as in the WP-0.2 trial.
std::vector<unsigned char> raw_hello(const std::string& kind) {
    unsigned client_version = 0x0303;
    std::vector<unsigned> suites;
    std::vector<unsigned char> ext;
    const unsigned char sigalg_ext[] = {0x00, 0x0d, 0x00, 0x04, 0x00, 0x02, 0x04, 0x03};
    const unsigned char groups_ext[] = {0x00, 0x0a, 0x00, 0x04, 0x00, 0x02, 0x00, 0x17};
    const unsigned char points_ext[] = {0x00, 0x0b, 0x00, 0x02, 0x01, 0x00};
    if (kind == "tls11") {
        client_version = 0x0302;
        suites.push_back(0xC009);
        suites.push_back(0xC013);
    } else if (kind == "rsa-kx") {
        suites.push_back(0x009C);
        suites.push_back(0x009D);
        ext.insert(ext.end(), sigalg_ext, sigalg_ext + sizeof sigalg_ext);
    } else {  // ecdhe-cbc
        suites.push_back(0xC023);
        suites.push_back(0xC009);
        ext.insert(ext.end(), sigalg_ext, sigalg_ext + sizeof sigalg_ext);
        ext.insert(ext.end(), groups_ext, groups_ext + sizeof groups_ext);
        ext.insert(ext.end(), points_ext, points_ext + sizeof points_ext);
    }
    std::vector<unsigned char> body;
    put16(body, client_version);
    unsigned char random[32];
    security::random_bytes(random, sizeof random);
    body.insert(body.end(), random, random + sizeof random);
    body.push_back(0);
    put16(body, static_cast<unsigned>(suites.size() * 2));
    for (unsigned s : suites) {
        put16(body, s);
    }
    body.push_back(1);
    body.push_back(0);
    if (!ext.empty()) {
        put16(body, static_cast<unsigned>(ext.size()));
        body.insert(body.end(), ext.begin(), ext.end());
    }
    std::vector<unsigned char> hs;
    hs.push_back(0x01);
    hs.push_back(static_cast<unsigned char>((body.size() >> 16) & 0xFF));
    put16(hs, static_cast<unsigned>(body.size() & 0xFFFF));
    hs.insert(hs.end(), body.begin(), body.end());
    std::vector<unsigned char> rec;
    rec.push_back(0x16);
    put16(rec, 0x0301);
    put16(rec, static_cast<unsigned>(hs.size()));
    rec.insert(rec.end(), hs.begin(), hs.end());
    return rec;
}

// The server must refuse the raw input: no established event, closed with a
// reason containing the given text, and nothing but an alert sent back.
void expect_server_refuses(const std::vector<unsigned char>& input, const char* reason_part) {
    Net n;
    auto server_id = make_identity("server");
    auto client_id = make_identity("client");
    TlsServer server;
    CHECK(server.start(n.io, make_context(transport::TlsRole::server, server_id),
                       transport::pin_fingerprint(client_id->fingerprint())));
    const std::string reply = raw_exchange(server.listener->port(), input);
    std::printf("    reply: %u bytes%s\n", static_cast<unsigned>(reply.size()),
                reply.empty() ? "" : (reply[0] == 0x15 ? " (alert record)" : " (NOT an alert)"));
    CHECK(reply.empty() || reply[0] == 0x15);
    CHECK(wait_for([&] { return server.side(0) && server.side(0)->closed_count() == 1; }));
    Side* s = server.side(0);
    if (s) {
        std::printf("    server closed: %s\n", s->reason_text().c_str());
        CHECK(s->established_count() == 0);
        CHECK(s->size() == 0);
        CHECK(s->reason_text().find(reason_part) != std::string::npos);
    }
    server.stop();
}

}  // namespace

TEST_CASE("tls.handshake_echo_tls12") {
    handshake_and_echo(transport::TlsVersions::tls12_only, "TLSv1.2");
}

TEST_CASE("tls.handshake_echo_tls13") {
    handshake_and_echo(transport::TlsVersions::tls13_only, "TLSv1.3");
}

TEST_CASE("tls.tc201_plain_tcp_peer_disconnected") {
    const std::string text = "GET / HTTP/1.0\r\nHost: plant\r\n\r\nplain text, no TLS\r\n";
    expect_server_refuses(std::vector<unsigned char>(text.begin(), text.end()), "handshake");
}

TEST_CASE("tls.tc202_refuses_tls11") {
    expect_server_refuses(raw_hello("tls11"), "version");
}

TEST_CASE("tls.tc202_refuses_rsa_kx") {
    expect_server_refuses(raw_hello("rsa-kx"), "cipher suite");
}

TEST_CASE("tls.tc202_refuses_cbc") {
    expect_server_refuses(raw_hello("ecdhe-cbc"), "cipher suite");
}

TEST_CASE("tls.pin_mismatch_refused") {
    Net n;
    auto server_id = make_identity("server");
    auto client_id = make_identity("client");
    auto stranger = make_identity("stranger");
    TlsServer server;
    CHECK(server.start(n.io, make_context(transport::TlsRole::server, server_id),
                       transport::pin_fingerprint(client_id->fingerprint())));
    // The client expects a different server certificate.
    Side client;
    CHECK(connect_client(n.io, server.listener->port(),
                         make_context(transport::TlsRole::client, client_id),
                         transport::pin_fingerprint(stranger->fingerprint()), client));
    CHECK(wait_for([&] { return client.closed_count() == 1; }));
    std::printf("    client closed: %s\n", client.reason_text().c_str());
    CHECK(client.established_count() == 0);
    CHECK(client.reason_text().find("not authorised") != std::string::npos);
    CHECK(client.reason_text().find(server_id->fingerprint()) != std::string::npos);
    CHECK(wait_for([&] { return server.side(0) && server.side(0)->closed_count() == 1; }));
    CHECK(server.side(0) && server.side(0)->established_count() == 0);

    // The server does not know this client.
    Side client2;
    CHECK(connect_client(n.io, server.listener->port(),
                         make_context(transport::TlsRole::client, stranger),
                         transport::pin_fingerprint(server_id->fingerprint()), client2));
    CHECK(wait_for([&] { return server.side(1) && server.side(1)->closed_count() == 1; }));
    if (server.side(1)) {
        std::printf("    server closed: %s\n", server.side(1)->reason_text().c_str());
        CHECK(server.side(1)->established_count() == 0);
        CHECK(server.side(1)->reason_text().find("not authorised") != std::string::npos);
    }
    CHECK(wait_for([&] { return client2.closed_count() == 1; }));
    CHECK(client2.established_count() == 0 || client2.closed_count() == 1);
    server.stop();
}

TEST_CASE("tls.client_without_certificate_refused") {
    Net n;
    auto server_id = make_identity("server");
    auto client_id = make_identity("client");
    TlsServer server;
    CHECK(server.start(n.io, make_context(transport::TlsRole::server, server_id),
                       transport::pin_fingerprint(client_id->fingerprint())));
    auto ctx = transport::TlsContext::create_client_without_certificate_for_tests(client_id);
    CHECK(ctx.ok());
    Side client;
    CHECK(connect_client(n.io, server.listener->port(), ctx.take(),
                         transport::pin_fingerprint(server_id->fingerprint()), client));
    CHECK(wait_for([&] { return server.side(0) && server.side(0)->closed_count() == 1; }));
    if (server.side(0)) {
        std::printf("    server closed: %s\n", server.side(0)->reason_text().c_str());
        CHECK(server.side(0)->established_count() == 0);
        CHECK(server.side(0)->reason_text().find("certificate") != std::string::npos);
    }
    if (client.session) {
        client.session->abort();
    }
    wait_for([&] { return client.closed_count() == 1; });  // before client goes away
    server.stop();
}

TEST_CASE("tls.parallel_sessions") {
    Net n;
    auto server_id = make_identity("server");
    auto client_id = make_identity("client");
    TlsServer server;
    CHECK(server.start(n.io, make_context(transport::TlsRole::server, server_id),
                       transport::pin_fingerprint(client_id->fingerprint())));
    auto client_ctx = make_context(transport::TlsRole::client, client_id);
    const int kCount = 16;
    std::vector<std::unique_ptr<Side>> clients;
    for (int i = 0; i < kCount; ++i) {
        clients.push_back(std::unique_ptr<Side>(new Side));
        CHECK(connect_client(n.io, server.listener->port(), client_ctx,
                             transport::pin_fingerprint(server_id->fingerprint()),
                             *clients.back()));
    }
    // A client whose connection failed has no session; the failure has been
    // counted above, and the client is skipped instead of crashing the test.
    std::vector<std::string> texts;
    for (int i = 0; i < kCount; ++i) {
        texts.push_back(pattern(256u * 1024u, static_cast<unsigned>(i + 10)));
        if (!clients[i]->session) {
            continue;
        }
        CHECK(wait_for([&] { return clients[i]->established_count() == 1; }));
        CHECK(clients[i]->session->send(texts[i]).ok());
    }
    for (int i = 0; i < kCount; ++i) {
        if (!clients[i]->session) {
            continue;
        }
        CHECK(wait_for([&] { return clients[i]->size() >= texts[i].size(); }));
        std::lock_guard<std::mutex> lock(clients[i]->m);
        CHECK(clients[i]->data == texts[i]);
    }
    for (auto& c : clients) {
        if (c->session) {
            c->session->abort();
        }
    }
    for (auto& c : clients) {
        if (c->session) {
            CHECK(wait_for([&] { return c->closed_count() == 1; }));
        }
    }
    server.stop();
}

TEST_CASE("tls.send_back_pressure") {
    Net n;
    auto server_id = make_identity("server");
    auto client_id = make_identity("client");
    TlsServer server;
    server.echo = false;
    CHECK(server.start(n.io, make_context(transport::TlsRole::server, server_id),
                       transport::pin_fingerprint(client_id->fingerprint())));
    // The client's connection has a small queue.
    auto conn = [&]() {
        transport::DialConfig dc;
        dc.host = "127.0.0.1";
        dc.port = server.listener->port();
        dc.limits.send_queue_bytes = 512u * 1024u;
        std::mutex m;
        std::shared_ptr<transport::Connection> c;
        auto d = transport::Dialer::start(n.io, dc, [&](spancom::Result<std::shared_ptr<transport::Connection>> r) {
            std::lock_guard<std::mutex> lock(m);
            if (r.ok()) {
                c = r.take();
            }
        });
        wait_for([&] {
            std::lock_guard<std::mutex> lock(m);
            return c != nullptr;
        });
        d->cancel();
        return c;
    }();
    CHECK(conn != nullptr);
    if (!conn) {
        return;
    }
    Side client;
    auto s = transport::TlsSession::create(make_context(transport::TlsRole::client, client_id),
                                           conn,
                                           transport::pin_fingerprint(server_id->fingerprint()),
                                           client.handlers(false));
    client.session = s;
    s->begin();
    CHECK(wait_for([&] { return client.established_count() == 1; }));
    CHECK(wait_for([&] { return server.side(0) && server.side(0)->established_count() == 1; }));
    // The server stops reading: the client's queue fills and sends are refused.
    std::shared_ptr<transport::TlsSession> server_session;
    {
        std::lock_guard<std::mutex> lock(server.side(0)->m);
        server_session = server.side(0)->session;
    }
    server_session->connection()->set_reading(false);
    std::string accepted;
    bool refused = false;
    for (int i = 0; i < 4096 && !refused; ++i) {
        const std::string chunk = pattern(64u * 1024u, static_cast<unsigned>(i));
        const Error e = s->send(chunk);
        if (e.code() == ErrorCode::too_large) {
            refused = true;
        } else {
            CHECK(e.ok());
            accepted += chunk;
        }
        if (i % 16 == 15) {
            Sleep(5);
        }
    }
    std::printf("    accepted %u KiB before the queue refused\n",
                static_cast<unsigned>(accepted.size() / 1024u));
    CHECK(refused);
    // Reading resumes: exactly the accepted bytes arrive, in order.
    server_session->connection()->set_reading(true);
    CHECK(wait_for([&] { return server.side(0)->size() >= accepted.size(); }, 60000));
    {
        std::lock_guard<std::mutex> lock(server.side(0)->m);
        CHECK(server.side(0)->data == accepted);
    }
    s->abort();
    CHECK(wait_for([&] { return client.closed_count() == 1; }));
    server.stop();
}

TEST_CASE("tls.close_notify") {
    Net n;
    auto server_id = make_identity("server");
    auto client_id = make_identity("client");
    TlsServer server;
    CHECK(server.start(n.io, make_context(transport::TlsRole::server, server_id),
                       transport::pin_fingerprint(client_id->fingerprint())));
    Side client;
    CHECK(connect_client(n.io, server.listener->port(),
                         make_context(transport::TlsRole::client, client_id),
                         transport::pin_fingerprint(server_id->fingerprint()), client));
    CHECK(wait_for([&] { return client.established_count() == 1; }));
    CHECK(client.session->send("last words").ok());
    CHECK(wait_for([&] { return server.side(0) && server.side(0)->size() == 10; }));
    client.session->close();
    CHECK(wait_for([&] { return server.side(0)->closed_count() == 1; }));
    std::printf("    server saw: %s\n", server.side(0)->reason_text().c_str());
    CHECK(server.side(0)->reason.ok());
    CHECK(wait_for([&] { return client.closed_count() == 1; }));
    std::printf("    client saw: %s\n", client.reason_text().c_str());
    CHECK(client.reason.ok());
    CHECK(client.session->send("too late").code() == ErrorCode::io_error);
    server.stop();
}
