// Helpers for the transport tests (WP-1.2). Test code only.
#pragma once

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "transport/io_service.h"
#include "transport/tcp.h"

namespace spancom {
namespace test {

// Waits until pred() is true or the time is up; returns pred().
inline bool wait_for(const std::function<bool()>& pred, unsigned ms = 10000) {
    const ULONGLONG end = GetTickCount64() + ms;
    while (!pred()) {
        if (GetTickCount64() > end) {
            return pred();
        }
        Sleep(2);
    }
    return true;
}

// Winsock and an I/O service with four worker threads.
struct Net {
    transport::WinsockScope winsock;
    transport::IoService io;
    Net() { io.start(4); }
    ~Net() { io.stop(); }
};

// Collects everything received on a connection and its close reason.
struct Sink {
    std::mutex m;
    std::string data;
    int closed = 0;
    Error reason;

    transport::Connection::Handlers handlers() {
        transport::Connection::Handlers h;
        h.on_data = [this](const std::uint8_t* p, std::size_t n) {
            std::lock_guard<std::mutex> lock(m);
            data.append(reinterpret_cast<const char*>(p), n);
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
    int closed_count() {
        std::lock_guard<std::mutex> lock(m);
        return closed;
    }
    std::string text() {
        std::lock_guard<std::mutex> lock(m);
        return data;
    }
};

// A listener whose accepted connections echo everything back.
struct EchoServer {
    std::shared_ptr<transport::Listener> listener;
    std::mutex m;
    std::vector<std::shared_ptr<transport::Connection>> conns;
    std::atomic<int> accepted{0};
    std::atomic<int> refused{0};
    std::string last_refused;

    Error start(transport::IoService& io, transport::ListenerConfig cfg) {
        transport::Listener::Handlers h;
        h.on_accept = [this](std::shared_ptr<transport::Connection> c) {
            {
                std::lock_guard<std::mutex> lock(m);
                conns.push_back(c);
            }
            std::weak_ptr<transport::Connection> weak = c;
            transport::Connection::Handlers ch;
            ch.on_data = [weak](const std::uint8_t* p, std::size_t n) {
                if (auto self = weak.lock()) {
                    self->send(std::string(reinterpret_cast<const char*>(p), n));
                }
            };
            ch.on_closed = [](const Error&) {};
            c->start(ch);
            ++accepted;
        };
        h.on_refused = [this](const std::string& remote, const std::string&) {
            std::lock_guard<std::mutex> lock(m);
            last_refused = remote;
            ++refused;
        };
        h.on_error = [](const Error&) {};
        auto r = transport::Listener::create(io, cfg, h);
        if (!r.ok()) {
            return r.error();
        }
        listener = r.take();
        return Error::success();
    }
    void stop() {
        if (listener) {
            listener->stop();
        }
        std::lock_guard<std::mutex> lock(m);
        for (auto& c : conns) {
            c->abort();
        }
    }
};

// Dials synchronously; null on failure (the error is printed).
inline std::shared_ptr<transport::Connection> dial(transport::IoService& io,
                                                   const std::string& host, std::uint16_t port,
                                                   Error* error = nullptr) {
    std::mutex m;
    std::condition_variable cv;
    bool done = false;
    Result<std::shared_ptr<transport::Connection>> result{Error(ErrorCode::internal, "none")};
    transport::DialConfig cfg;
    cfg.host = host;
    cfg.port = port;
    cfg.timeout_ms = 5000;
    auto dialer = transport::Dialer::start(
        io, cfg, [&](Result<std::shared_ptr<transport::Connection>> r) {
            std::lock_guard<std::mutex> lock(m);
            result = std::move(r);
            done = true;
            cv.notify_all();
        });
    {
        std::unique_lock<std::mutex> lock(m);
        cv.wait_for(lock, std::chrono::seconds(30), [&] { return done; });
    }
    dialer->cancel();
    if (!result.ok()) {
        if (error != nullptr) {
            *error = result.error();
        } else {
            std::printf("    dial %s:%u failed: %s\n", host.c_str(), port,
                        result.error().to_string().c_str());
        }
        return nullptr;
    }
    return result.take();
}

// One TCP table of the system (IPv4 or IPv6, listeners or connections),
// read into a buffer that grows until the table fits. Empty on failure.
inline std::vector<unsigned char> tcp_table(ULONG family, TCP_TABLE_CLASS cls) {
    std::vector<unsigned char> buf(64u * 1024u);
    for (int attempt = 0; attempt < 8; ++attempt) {
        DWORD size = static_cast<DWORD>(buf.size());
        const DWORD rc = GetExtendedTcpTable(buf.data(), &size, FALSE, family, cls, 0);
        if (rc == NO_ERROR) {
            return buf;
        }
        if (rc != ERROR_INSUFFICIENT_BUFFER) {
            break;
        }
        buf.resize(static_cast<std::size_t>(size) * 2u);
    }
    return std::vector<unsigned char>();
}

// Listening TCP sockets owned by a process (IPv4 and IPv6 tables).
inline std::vector<std::uint16_t> listening_ports(DWORD pid) {
    std::vector<std::uint16_t> ports;
    for (ULONG family : {static_cast<ULONG>(AF_INET), static_cast<ULONG>(AF_INET6)}) {
        const std::vector<unsigned char> buf = tcp_table(family, TCP_TABLE_OWNER_PID_LISTENER);
        if (buf.empty()) {
            continue;
        }
        if (family == AF_INET) {
            const MIB_TCPTABLE_OWNER_PID* t = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(buf.data());
            for (DWORD i = 0; i < t->dwNumEntries; ++i) {
                if (t->table[i].dwOwningPid == pid) {
                    ports.push_back(ntohs(static_cast<u_short>(t->table[i].dwLocalPort)));
                }
            }
        } else {
            const MIB_TCP6TABLE_OWNER_PID* t =
                reinterpret_cast<const MIB_TCP6TABLE_OWNER_PID*>(buf.data());
            for (DWORD i = 0; i < t->dwNumEntries; ++i) {
                if (t->table[i].dwOwningPid == pid) {
                    ports.push_back(ntohs(static_cast<u_short>(t->table[i].dwLocalPort)));
                }
            }
        }
    }
    return ports;
}

// Established connections of a process to the given remote port.
inline int connections_to(DWORD pid, std::uint16_t remote_port) {
    int n = 0;
    for (ULONG family : {static_cast<ULONG>(AF_INET), static_cast<ULONG>(AF_INET6)}) {
        const std::vector<unsigned char> buf =
            tcp_table(family, TCP_TABLE_OWNER_PID_CONNECTIONS);
        if (buf.empty()) {
            continue;
        }
        if (family == AF_INET) {
            const MIB_TCPTABLE_OWNER_PID* t = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(buf.data());
            for (DWORD i = 0; i < t->dwNumEntries; ++i) {
                if (t->table[i].dwOwningPid == pid &&
                    ntohs(static_cast<u_short>(t->table[i].dwRemotePort)) == remote_port &&
                    t->table[i].dwState == MIB_TCP_STATE_ESTAB) {
                    ++n;
                }
            }
        } else {
            const MIB_TCP6TABLE_OWNER_PID* t =
                reinterpret_cast<const MIB_TCP6TABLE_OWNER_PID*>(buf.data());
            for (DWORD i = 0; i < t->dwNumEntries; ++i) {
                if (t->table[i].dwOwningPid == pid &&
                    ntohs(static_cast<u_short>(t->table[i].dwRemotePort)) == remote_port &&
                    t->table[i].dwState == MIB_TCP_STATE_ESTAB) {
                    ++n;
                }
            }
        }
    }
    return n;
}

}  // namespace test
}  // namespace spancom
