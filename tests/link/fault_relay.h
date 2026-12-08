// Test helpers for the link tests (WP-1.5). Test code only.
//
// FaultRelay: a TCP relay on the loopback address that passes bytes between a
// client and a target port, and can "cut the cable": while cut it reads and
// drops everything in both directions and keeps the sockets open, as a
// broken network path would.
//
// RefusingPeer: accepts TCP connections and closes them at once, recording
// the time of each attempt.
#pragma once

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "link/timer.h"

namespace spancom {
namespace test {

inline SOCKET listen_loopback(std::uint16_t* port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a);
    int len = sizeof a;
    getsockname(s, reinterpret_cast<sockaddr*>(&a), &len);
    listen(s, 16);
    *port = ntohs(a.sin_port);
    return s;
}

class FaultRelay {
public:
    explicit FaultRelay(std::uint16_t target) : target_(target), cut_(false), stop_(false) {
        listen_ = listen_loopback(&port_);
        accept_thread_ = std::thread([this]() { accept_loop(); });
    }
    ~FaultRelay() { stop(); }
    FaultRelay(const FaultRelay&) = delete;
    FaultRelay& operator=(const FaultRelay&) = delete;

    std::uint16_t port() const { return port_; }
    // Breaks every connection now (both sides see the connection close).
    // The sockets are shut down, not closed, so that their handles cannot be
    // reused while a pump thread still uses them; they are closed at stop().
    void reset() {
        std::lock_guard<std::mutex> lock(m_);
        for (SOCKET s : sockets_) {
            shutdown(s, SD_BOTH);
        }
    }
    void cut() { cut_ = true; }
    void restore() { cut_ = false; }
    int connections() const { return connections_; }

    void stop() {
        if (stop_.exchange(true)) {
            return;
        }
        closesocket(listen_);
        if (accept_thread_.joinable()) {
            accept_thread_.join();
        }
        std::vector<std::thread> pumps;
        {
            std::lock_guard<std::mutex> lock(m_);
            for (SOCKET s : sockets_) {
                shutdown(s, SD_BOTH);
                closesocket(s);
            }
            sockets_.clear();
            pumps.swap(pumps_);
        }
        for (std::thread& t : pumps) {
            t.join();
        }
    }

private:
    void accept_loop() {
        while (!stop_) {
            SOCKET client = accept(listen_, nullptr, nullptr);
            if (client == INVALID_SOCKET) {
                return;
            }
            SOCKET server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            sockaddr_in a = {};
            a.sin_family = AF_INET;
            a.sin_port = htons(target_);
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            if (connect(server, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
                closesocket(client);
                closesocket(server);
                continue;
            }
            ++connections_;
            std::lock_guard<std::mutex> lock(m_);
            sockets_.push_back(client);
            sockets_.push_back(server);
            pumps_.push_back(std::thread([this, client, server]() { pump(client, server); }));
            pumps_.push_back(std::thread([this, client, server]() { pump(server, client); }));
        }
    }

    // Copies from one socket to the other; while cut, reads and drops.
    void pump(SOCKET from, SOCKET to) {
        std::vector<char> storage(16384);
        char* buf = storage.data();
        for (;;) {
            const int n = recv(from, buf, static_cast<int>(storage.size()), 0);
            if (n <= 0) {
                break;
            }
            if (!cut_) {
                int sent = 0;
                while (sent < n) {
                    const int k = send(to, buf + sent, n - sent, 0);
                    if (k <= 0) {
                        break;
                    }
                    sent += k;
                }
            }
        }
        shutdown(to, SD_SEND);
    }

    std::uint16_t target_;
    std::uint16_t port_ = 0;
    SOCKET listen_ = INVALID_SOCKET;
    std::atomic<bool> cut_;
    std::atomic<bool> stop_;
    std::atomic<int> connections_{0};
    std::thread accept_thread_;
    std::mutex m_;
    std::vector<SOCKET> sockets_;
    std::vector<std::thread> pumps_;
};

class RefusingPeer {
public:
    RefusingPeer() : stop_(false) {
        listen_ = listen_loopback(&port_);
        thread_ = std::thread([this]() {
            while (!stop_) {
                SOCKET s = accept(listen_, nullptr, nullptr);
                if (s == INVALID_SOCKET) {
                    return;
                }
                {
                    std::lock_guard<std::mutex> lock(m_);
                    times_.push_back(link::TimerService::now_ms());
                }
                closesocket(s);
            }
        });
    }
    ~RefusingPeer() {
        stop_ = true;
        closesocket(listen_);
        thread_.join();
    }
    RefusingPeer(const RefusingPeer&) = delete;
    RefusingPeer& operator=(const RefusingPeer&) = delete;

    std::uint16_t port() const { return port_; }
    std::vector<std::uint64_t> times() {
        std::lock_guard<std::mutex> lock(m_);
        return times_;
    }

private:
    std::uint16_t port_ = 0;
    SOCKET listen_ = INVALID_SOCKET;
    std::atomic<bool> stop_;
    std::thread thread_;
    std::mutex m_;
    std::vector<std::uint64_t> times_;
};

}  // namespace test
}  // namespace spancom
