// Helper for transport.tc102_dialer_has_no_listener (WP-1.2): dials the given
// host and port with the product's dialer, sends "hello" and stays connected
// until the other side closes. Exit code 0 when that happened as expected.
// Test code only.
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

#include "transport/io_service.h"
#include "transport/tcp.h"

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc != 3) {
        std::fprintf(stderr, "usage: dial_helper <host> <port>\n");
        return 2;
    }
    spancom::transport::WinsockScope winsock;
    spancom::transport::IoService io;
    if (!io.start(2).ok()) {
        return 3;
    }
    std::atomic<int> state(0);  // 0 dialing, 1 connected, 2 closed, -1 failed
    std::shared_ptr<spancom::transport::Connection> conn;
    spancom::transport::DialConfig cfg;
    cfg.host = argv[1];
    cfg.port = static_cast<std::uint16_t>(std::atoi(argv[2]));
    auto dialer = spancom::transport::Dialer::start(
        io, cfg, [&](spancom::Result<std::shared_ptr<spancom::transport::Connection>> r) {
            if (!r.ok()) {
                std::fprintf(stderr, "dial failed: %s\n", r.error().to_string().c_str());
                state = -1;
                return;
            }
            conn = r.take();
            spancom::transport::Connection::Handlers h;
            h.on_data = [](const std::uint8_t*, std::size_t n) {
                std::printf("    [helper] received %u bytes\n", static_cast<unsigned>(n));
            };
            h.on_closed = [&state](const spancom::Error& e) {
                std::printf("    [helper] closed: %s\n", e.to_string().c_str());
                state = 2;
            };
            std::printf("    [helper] connected from %s\n", conn->local_endpoint().c_str());
            // "Connected" before start(): the close can arrive at once and
            // must not be overwritten.
            state = 1;
            conn->start(h);
            conn->send("hello");
        });
    const ULONGLONG end = GetTickCount64() + 30000;
    while ((state == 0 || state == 1) && GetTickCount64() < end) {
        Sleep(10);
    }
    dialer->cancel();
    const int result = state.load();
    if (conn) {
        conn->abort();
    }
    io.stop();
    return result == 2 ? 0 : 1;
}
