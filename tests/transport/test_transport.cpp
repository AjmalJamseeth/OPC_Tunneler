// WP-1.2: transport tests, TC-101 to TC-104 (Part 3, 4.2) and the module's
// own behaviour.
#include "transport_test_util.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "core/net_address.h"
#include "testrunner.h"

using spancom::Error;
using spancom::ErrorCode;
using spancom::test::EchoServer;
using spancom::test::Net;
using spancom::test::Sink;
using spancom::test::wait_for;
namespace transport = spancom::transport;
namespace net = spancom::net;

namespace {

// Loopback only: an empty allow-list admits nobody (owner decision).
transport::ListenerConfig any_port() {
    transport::ListenerConfig cfg;
    cfg.port = 0;
    std::string why;
    net::AllowList::parse(std::vector<std::string>{"127.0.0.0/8", "::1"}, &cfg.allow, &why);
    return cfg;
}

// Sends text on a fresh connection and waits for the same text back.
bool echo_round_trip(transport::IoService& io, const std::string& host, std::uint16_t port,
                     const std::string& text) {
    auto c = spancom::test::dial(io, host, port);
    if (!c) {
        std::printf("    dial %s failed\n", host.c_str());
        return false;
    }
    Sink sink;
    c->start(sink.handlers());
    CHECK(c->send(text).ok());
    const bool ok = wait_for([&] { return sink.size() >= text.size(); });
    c->abort();
    wait_for([&] { return sink.closed_count() == 1; });
    return ok && sink.text() == text;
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

std::uint16_t free_port() {
    // A port that was free a moment ago: bind to 0, read it, close.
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

}  // namespace

TEST_CASE("transport.tc101_one_listening_port") {
    Net n;
    EchoServer server;
    CHECK(server.start(n.io, any_port()).ok());
    const std::uint16_t port = server.listener->port();
    CHECK(port != 0);
    // Exactly one listening socket in this process, on that port.
    const std::vector<std::uint16_t> ports = spancom::test::listening_ports(GetCurrentProcessId());
    std::printf("    listening ports of this process:");
    for (std::uint16_t p : ports) {
        std::printf(" %u", p);
    }
    std::printf("\n");
    // Windows lists a dual-stack socket in both its IPv4 and its IPv6 table,
    // so the same port can appear twice; TC-101 asks for a single port.
    std::vector<std::uint16_t> distinct = ports;
    std::sort(distinct.begin(), distinct.end());
    distinct.erase(std::unique(distinct.begin(), distinct.end()), distinct.end());
    CHECK(distinct.size() == 1 && distinct[0] == port);
    // That one port serves IPv4 and IPv6.
    CHECK(echo_round_trip(n.io, "127.0.0.1", port, "v4"));
    CHECK(echo_round_trip(n.io, "::1", port, "v6"));
    server.stop();
}

TEST_CASE("transport.tc102_dialer_has_no_listener") {
    Net n;
    EchoServer server;
    CHECK(server.start(n.io, any_port()).ok());
    const std::uint16_t port = server.listener->port();
    // The helper process dials, sends "hello", and stays connected until the
    // connection is closed by this side.
    std::wstring cmd = L"\"" + std::wstring(SPANCOM_DIAL_HELPER_PATH) + L"\" 127.0.0.1 " +
                       std::to_wstring(port);
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    CHECK(CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si,
                         &pi) != 0);
    // The first start of a freshly built helper can be slow (the virus
    // scanner examines it), so allow a generous time for its connection.
    const ULONGLONG started = GetTickCount64();
    CHECK(wait_for([&] { return server.accepted.load() == 1; }, 60000));
    std::printf("    helper connected after %llu ms\n", GetTickCount64() - started);
    CHECK(wait_for([&] {
        return spancom::test::connections_to(pi.dwProcessId, port) == 1;
    }));
    // The link is up, and the dialing process has no listening socket at all.
    const std::vector<std::uint16_t> ports = spancom::test::listening_ports(pi.dwProcessId);
    std::printf("    helper pid %lu: %u listening sockets, %d connection(s) to port %u\n",
                pi.dwProcessId, static_cast<unsigned>(ports.size()),
                spancom::test::connections_to(pi.dwProcessId, port), port);
    CHECK(ports.empty());
    server.stop();  // closes the connection; the helper then exits with 0
    CHECK(WaitForSingleObject(pi.hProcess, 15000) == WAIT_OBJECT_0);
    DWORD code = 99;
    GetExitCodeProcess(pi.hProcess, &code);
    std::printf("    helper exit code %lu\n", code);
    CHECK(code == 0);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

TEST_CASE("transport.tc103_ipv4") {
    Net n;
    EchoServer server;
    CHECK(server.start(n.io, any_port()).ok());
    CHECK(echo_round_trip(n.io, "127.0.0.1", server.listener->port(), "ipv4 literal"));
    server.stop();
}

TEST_CASE("transport.tc103_ipv6") {
    Net n;
    EchoServer server;
    CHECK(server.start(n.io, any_port()).ok());
    CHECK(echo_round_trip(n.io, "::1", server.listener->port(), "ipv6 literal"));
    server.stop();
}

TEST_CASE("transport.tc103_hostname") {
    Net n;
    EchoServer server;
    CHECK(server.start(n.io, any_port()).ok());
    CHECK(echo_round_trip(n.io, "localhost", server.listener->port(), "host name"));
    server.stop();
}

TEST_CASE("transport.tc104_refused_before_any_byte") {
    Net n;
    EchoServer server;
    transport::ListenerConfig cfg = any_port();
    std::string why;
    CHECK(net::AllowList::parse({"10.0.0.0/8", "fd00::/8"}, &cfg.allow, &why));
    CHECK(server.start(n.io, cfg).ok());
    const std::uint16_t port = server.listener->port();

    // A plain socket client: connect, send nothing, see what comes back.
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);
    DWORD timeout_ms = 5000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms),
               sizeof timeout_ms);
    char b[64];
    const int got = recv(s, b, sizeof b, 0);
    const int err = got < 0 ? WSAGetLastError() : 0;
    std::printf("    client recv: %d (error %d)\n", got, err);
    // Closed (0) or reset, and in either case no data.
    CHECK(got == 0 || (got < 0 && err == WSAECONNRESET));
    closesocket(s);

    CHECK(wait_for([&] { return server.refused.load() >= 1; }));
    Sleep(200);
    CHECK(server.refused.load() == 1);
    CHECK(server.accepted.load() == 0);
    {
        std::lock_guard<std::mutex> lock(server.m);
        std::printf("    refused event: %s\n", server.last_refused.c_str());
        CHECK(server.last_refused.find("127.0.0.1:") == 0);
    }
    server.stop();
}

TEST_CASE("transport.allow_list_admits_listed") {
    Net n;
    EchoServer server;
    transport::ListenerConfig cfg = any_port();
    std::string why;
    CHECK(net::AllowList::parse({"127.0.0.0/8", "::1"}, &cfg.allow, &why));
    CHECK(server.start(n.io, cfg).ok());
    CHECK(echo_round_trip(n.io, "127.0.0.1", server.listener->port(), "admitted v4"));
    CHECK(echo_round_trip(n.io, "::1", server.listener->port(), "admitted v6"));
    CHECK(server.refused.load() == 0);
    server.stop();
}

TEST_CASE("transport.echo_16_mib") {
    Net n;
    EchoServer server;
    transport::ListenerConfig cfg = any_port();
    cfg.limits.send_queue_bytes = 64u * 1024u * 1024u;
    CHECK(server.start(n.io, cfg).ok());
    auto c = spancom::test::dial(n.io, "127.0.0.1", server.listener->port());
    CHECK(c != nullptr);
    if (!c) {
        return;
    }
    Sink sink;
    c->start(sink.handlers());
    const std::string data = pattern(16u * 1024u * 1024u, 7);
    std::size_t sent = 0;
    while (sent < data.size()) {
        const std::size_t chunk = std::min<std::size_t>(256u * 1024u, data.size() - sent);
        const Error e = c->send(data.substr(sent, chunk));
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
    CHECK(wait_for([&] { return sink.size() >= data.size(); }, 60000));
    CHECK(sink.size() == data.size());
    CHECK(sink.text() == data);
    c->abort();
    CHECK(wait_for([&] { return sink.closed_count() == 1; }));  // before sink goes away
    server.stop();
}

TEST_CASE("transport.many_connections") {
    Net n;
    EchoServer server;
    CHECK(server.start(n.io, any_port()).ok());
    const std::uint16_t port = server.listener->port();
    const int kCount = 32;
    std::vector<std::shared_ptr<transport::Connection>> conns;
    std::vector<std::unique_ptr<Sink>> sinks;
    std::vector<std::string> texts;
    for (int i = 0; i < kCount; ++i) {
        auto c = spancom::test::dial(n.io, (i % 2) ? "127.0.0.1" : "::1", port);
        CHECK(c != nullptr);
        if (!c) {
            return;
        }
        sinks.push_back(std::unique_ptr<Sink>(new Sink));
        c->start(sinks.back()->handlers());
        conns.push_back(c);
        texts.push_back(pattern(100000, static_cast<unsigned>(i)));
    }
    for (int i = 0; i < kCount; ++i) {
        CHECK(conns[i]->send(texts[i]).ok());
    }
    for (int i = 0; i < kCount; ++i) {
        CHECK(wait_for([&] { return sinks[i]->size() >= texts[i].size(); }));
        CHECK(sinks[i]->text() == texts[i]);
    }
    CHECK(server.accepted.load() == kCount);
    for (auto& c : conns) {
        c->abort();
    }
    for (auto& s : sinks) {
        CHECK(wait_for([&] { return s->closed_count() == 1; }));  // before the sinks go away
    }
    server.stop();
}

TEST_CASE("transport.send_queue_limit") {
    Net n;
    // A peer that accepts and never reads.
    SOCKET l = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(l, reinterpret_cast<sockaddr*>(&a), sizeof a);
    int len = sizeof a;
    getsockname(l, reinterpret_cast<sockaddr*>(&a), &len);
    listen(l, 1);
    std::uint16_t port = ntohs(a.sin_port);

    transport::DialConfig dc;
    dc.host = "127.0.0.1";
    dc.port = port;
    dc.limits.send_queue_bytes = 256u * 1024u;
    std::mutex m;
    std::shared_ptr<transport::Connection> c;
    auto d = transport::Dialer::start(n.io, dc, [&](spancom::Result<std::shared_ptr<transport::Connection>> r) {
        std::lock_guard<std::mutex> lock(m);
        if (r.ok()) {
            c = r.take();
        }
    });
    SOCKET peer = accept(l, nullptr, nullptr);
    CHECK(wait_for([&] {
        std::lock_guard<std::mutex> lock(m);
        return c != nullptr;
    }));
    d->cancel();
    if (!c) {
        closesocket(peer);
        closesocket(l);
        return;
    }
    Sink sink;
    c->start(sink.handlers());
    // A single send larger than the whole queue is refused at once.
    CHECK(c->send(std::string(300u * 1024u, 'x')).code() == ErrorCode::too_large);
    // Keep sending: the peer never reads, so the queue fills and further
    // sends are refused instead of using more memory (NFR-002).
    std::size_t accepted = 0;
    bool refused = false;
    for (int i = 0; i < 4096 && !refused; ++i) {
        const Error e = c->send(std::string(64u * 1024u, 'y'));
        if (e.code() == ErrorCode::too_large) {
            refused = true;
        } else if (e.ok()) {
            accepted += 64u * 1024u;
        } else {
            break;
        }
        if (i % 16 == 15) {
            Sleep(5);  // let the kernel take what it will
        }
    }
    std::printf("    accepted %u KiB before the queue refused\n",
                static_cast<unsigned>(accepted / 1024u));
    CHECK(refused);
    CHECK(c->queued_bytes() <= 256u * 1024u);
    c->abort();
    CHECK(wait_for([&] { return sink.closed_count() == 1; }));
    // After the close every send is refused.
    CHECK(c->send("z").code() == ErrorCode::io_error);
    closesocket(peer);
    closesocket(l);
}

TEST_CASE("transport.peer_close_reported_once") {
    Net n;
    EchoServer server;
    CHECK(server.start(n.io, any_port()).ok());
    auto c = spancom::test::dial(n.io, "127.0.0.1", server.listener->port());
    CHECK(c != nullptr);
    if (!c) {
        return;
    }
    Sink sink;
    c->start(sink.handlers());
    CHECK(wait_for([&] { return server.accepted.load() == 1; }));
    {
        std::lock_guard<std::mutex> lock(server.m);
        server.conns[0]->close();  // graceful close from the peer
    }
    CHECK(wait_for([&] { return sink.closed_count() >= 1; }));
    CHECK(sink.reason.ok());
    c->abort();
    c->close();
    Sleep(200);
    CHECK(sink.closed_count() == 1);

    // Abort of a live connection: one notification as well.
    auto c2 = spancom::test::dial(n.io, "127.0.0.1", server.listener->port());
    CHECK(c2 != nullptr);
    if (!c2) {
        return;
    }
    Sink sink2;
    c2->start(sink2.handlers());
    c2->abort();
    CHECK(wait_for([&] { return sink2.closed_count() >= 1; }));
    Sleep(200);
    CHECK(sink2.closed_count() == 1);
    server.stop();
}

TEST_CASE("transport.dial_refused") {
    Net n;
    Error e;
    auto c = spancom::test::dial(n.io, "127.0.0.1", free_port(), &e);
    CHECK(c == nullptr);
    std::printf("    %s\n", e.to_string().c_str());
    CHECK(e.os_error() == WSAECONNREFUSED);
}

TEST_CASE("transport.dial_unknown_name") {
    Net n;
    Error e;
    auto c = spancom::test::dial(n.io, "no-such-host.invalid", 4855, &e);
    CHECK(c == nullptr);
    std::printf("    %s\n", e.to_string().c_str());
    CHECK(e.code() == ErrorCode::not_found);
    CHECK(e.message().find("no-such-host.invalid") != std::string::npos);
}

TEST_CASE("transport.port_in_use") {
    Net n;
    EchoServer first;
    CHECK(first.start(n.io, any_port()).ok());
    transport::ListenerConfig cfg = any_port();
    cfg.port = first.listener->port();
    EchoServer second;
    const Error e = second.start(n.io, cfg);
    std::printf("    %s\n", e.to_string().c_str());
    CHECK(!e.ok());
    CHECK(e.os_error() == WSAEADDRINUSE || e.os_error() == WSAEACCES);
    CHECK(e.message().find(std::to_string(cfg.port)) != std::string::npos);
    first.stop();
}

TEST_CASE("transport.stop_after_closing_everything") {
    transport::WinsockScope winsock;
    transport::IoService io;
    CHECK(io.start(4).ok());
    EchoServer server;
    CHECK(server.start(io, any_port()).ok());
    std::vector<std::shared_ptr<transport::Connection>> conns;
    std::atomic<int> calls_after_stop(0);
    std::atomic<bool> stopped(false);
    for (int i = 0; i < 8; ++i) {
        auto c = spancom::test::dial(io, "127.0.0.1", server.listener->port());
        CHECK(c != nullptr);
        if (!c) {
            return;
        }
        transport::Connection::Handlers h;
        h.on_data = [&](const std::uint8_t*, std::size_t) {
            if (stopped) {
                ++calls_after_stop;
            }
        };
        h.on_closed = [&](const Error&) {
            if (stopped) {
                ++calls_after_stop;
            }
        };
        c->start(h);
        c->send("ping");
        conns.push_back(c);
    }
    CHECK(wait_for([&] { return server.accepted.load() == 8; }));
    server.stop();
    for (auto& c : conns) {
        c->abort();
    }
    const ULONGLONG t0 = GetTickCount64();
    io.stop();
    stopped = true;
    const ULONGLONG ms = GetTickCount64() - t0;
    std::printf("    stop took %llu ms; outstanding operations %d\n", ms, io.outstanding());
    CHECK(ms < 2000);
    CHECK(io.outstanding() == 0);
    CHECK(!io.running());
    Sleep(100);
    CHECK(calls_after_stop.load() == 0);
}

TEST_CASE("transport.r04_send_never_calls_back") {
    // Review finding R-04: when WSASend failed at once and no receive was
    // pending, send() delivered on_closed on the caller's thread, where the
    // caller may hold locks that on_closed needs.
    Net n;
    SOCKET l = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(l, reinterpret_cast<sockaddr*>(&a), sizeof a);
    int len = sizeof a;
    getsockname(l, reinterpret_cast<sockaddr*>(&a), &len);
    listen(l, 1);
    auto c = spancom::test::dial(n.io, "127.0.0.1", ntohs(a.sin_port));
    SOCKET peer = accept(l, nullptr, nullptr);
    CHECK(c != nullptr);
    CHECK(peer != INVALID_SOCKET);
    if (!c || peer == INVALID_SOCKET) {
        closesocket(l);
        return;
    }
    std::atomic<DWORD> closed_on(0);
    transport::Connection::Handlers h;
    h.on_data = [](const std::uint8_t*, std::size_t) {};
    h.on_closed = [&](const Error&) { closed_on = GetCurrentThreadId(); };
    c->set_reading(false);  // no receive pending
    c->start(h);
    linger lg = {1, 0};
    setsockopt(peer, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&lg), sizeof lg);
    closesocket(peer);  // reset
    Sleep(100);
    for (int i = 0; i < 200 && c->send(std::string(1000, 'x')).ok(); ++i) {
        Sleep(1);
    }
    CHECK(wait_for([&] { return closed_on.load() != 0; }));
    CHECK(closed_on.load() != GetCurrentThreadId());
    closesocket(l);
}

TEST_CASE("transport.r09_listener_reports_when_it_cannot_accept") {
    // Review finding R-09: each accept whose start failed was lost for good,
    // and after four the listener accepted nothing, silently.
    Net n;
    std::atomic<bool> failing(false);
    std::atomic<int> errors(0);
    transport::ListenerConfig cfg = any_port();
    cfg.bind_address = "127.0.0.1";
    cfg.test_fail_accept = [&] { return failing.load(); };
    transport::Listener::Handlers h;
    h.on_accept = [](std::shared_ptr<transport::Connection> c) { c->abort(); };
    h.on_error = [&](const Error&) { ++errors; };
    auto l = transport::Listener::create(n.io, cfg, h);
    CHECK(l.ok());
    if (!l.ok()) {
        return;
    }
    auto listener = l.take();
    // A failed start is retried at the next completion: with starts failing
    // only for a moment, the listener keeps accepting.
    failing = true;
    auto c1 = spancom::test::dial(n.io, "127.0.0.1", listener->port());
    Sleep(100);
    failing = false;
    auto c2 = spancom::test::dial(n.io, "127.0.0.1", listener->port());
    CHECK(c2 != nullptr);
    auto c3 = spancom::test::dial(n.io, "127.0.0.1", listener->port());
    CHECK(c3 != nullptr);
    CHECK(errors.load() == 0);
    // With every start failing, the listener runs dry and says so, once.
    failing = true;
    for (int i = 0; i < 6; ++i) {
        auto c = spancom::test::dial(n.io, "127.0.0.1", listener->port());
        (void)c;
    }
    CHECK(wait_for([&] { return errors.load() == 1; }));
    Sleep(100);
    CHECK(errors.load() == 1);
    listener->stop();
}

TEST_CASE("transport.empty_allow_list_admits_nobody") {
    // Owner decision, 8 December 2026: a listener with an empty allow-list
    // admits no source address, and says why.
    Net n;
    transport::ListenerConfig cfg;  // allow-list empty
    cfg.bind_address = "127.0.0.1";
    std::atomic<int> accepted(0);
    std::mutex m;
    std::string reason;
    transport::Listener::Handlers h;
    h.on_accept = [&](std::shared_ptr<transport::Connection> c) {
        ++accepted;
        c->abort();
    };
    h.on_refused = [&](const std::string&, const std::string& why) {
        std::lock_guard<std::mutex> lock(m);
        reason = why;
    };
    auto l = transport::Listener::create(n.io, cfg, h);
    CHECK(l.ok());
    if (!l.ok()) {
        return;
    }
    auto listener = l.take();
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(listener->port());
    connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a);
    CHECK(wait_for([&] {
        std::lock_guard<std::mutex> lock(m);
        return !reason.empty();
    }));
    {
        std::lock_guard<std::mutex> lock(m);
        std::printf("    refused: %s\n", reason.c_str());
        CHECK_STR_EQ(reason, "allow-list empty: no partner can connect");
    }
    CHECK(accepted.load() == 0);
    closesocket(s);
    listener->stop();
}
