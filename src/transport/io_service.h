// I/O service (M-03): one Windows completion port and a pool of worker
// threads that complete overlapped socket operations (Part 2, 6.4).
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <thread>
#include <vector>

#include "core/error.h"
#include "core/unique_handle.h"

namespace spancom {
namespace transport {

// Initialises Winsock 2.2 for its lifetime. One per program, before any
// socket is used.
class WinsockScope {
public:
    WinsockScope();
    ~WinsockScope();
    WinsockScope(const WinsockScope&) = delete;
    WinsockScope& operator=(const WinsockScope&) = delete;
    bool ok() const { return ok_; }

private:
    bool ok_;
};

// Base of every overlapped operation; complete() runs on a worker thread.
//
// Ownership: an operation is created in a std::unique_ptr. When the I/O is
// started successfully the pointer is released to Windows, which holds it
// inside the OVERLAPPED structure until the completion port returns it; the
// worker thread then takes it back into a std::unique_ptr, calls complete()
// and deletes it. If starting fails, the starter keeps ownership.
struct IoOperation {
    IoOperation();
    virtual ~IoOperation() = default;
    // bytes transferred; error is 0 or a Windows error number.
    virtual void complete(std::uint32_t bytes, std::uint32_t error) = 0;

    // The OVERLAPPED pointer to pass to Windows.
    void* overlapped() { return block.ov; }
    // The operation that owns an OVERLAPPED pointer returned by Windows.
    static IoOperation* from_overlapped(void* ov);

    // OVERLAPPED is 20 bytes (x86) or 32 bytes (x64); stored opaquely so that
    // this header does not need <windows.h> (size checked in io_service.cpp).
    // It is the first member of a standard-layout block, followed by the
    // pointer back to the operation.
    struct Block {
        alignas(8) unsigned char ov[32];
        IoOperation* op;
    } block;
};

class IoService {
public:
    IoService();
    ~IoService();  // calls stop()
    IoService(const IoService&) = delete;
    IoService& operator=(const IoService&) = delete;

    // Creates the completion port and the worker threads.
    Error start(unsigned threads);

    // Waits (at most wait_ms) until every started operation has completed,
    // then ends the worker threads. Owners close their sockets first, so
    // that pending operations complete with an "aborted" error.
    void stop(unsigned wait_ms = 5000);

    bool running() const { return running_; }

    // Associates a socket with the completion port.
    Error attach(std::uintptr_t socket);

    // Runs fn on a worker thread.
    void post(std::function<void()> fn);

    // Every overlapped operation is counted from just before it is started
    // until complete() has returned; stop() waits for the count to reach 0.
    void begin_operation() { ++outstanding_; }
    void end_operation() { --outstanding_; }
    int outstanding() const { return outstanding_; }

private:
    void worker();

    UniqueHandle port_;  // the completion port
    std::vector<std::thread> threads_;
    std::atomic<int> outstanding_;
    std::atomic<bool> running_;
};

}  // namespace transport
}  // namespace spancom
