#include "transport/io_service.h"

#include <winsock2.h>
#include <windows.h>

#include <cstring>
#include <memory>

namespace spancom {
namespace transport {

static_assert(sizeof(OVERLAPPED) <= 32, "OVERLAPPED must fit the opaque storage");
static_assert(offsetof(IoOperation::Block, ov) == 0, "OVERLAPPED first in the block");

namespace {

const ULONG_PTR kQuitKey = 1;

// A function posted with IoService::post().
struct PostedCall : IoOperation {
    explicit PostedCall(std::function<void()> f) : fn(std::move(f)) {}
    void complete(std::uint32_t, std::uint32_t) override { fn(); }
    std::function<void()> fn;
};

}  // namespace

WinsockScope::WinsockScope() : ok_(false) {
    WSADATA data;
    ok_ = WSAStartup(MAKEWORD(2, 2), &data) == 0;
}

WinsockScope::~WinsockScope() {
    if (ok_) {
        WSACleanup();
    }
}

IoOperation::IoOperation() {
    std::memset(block.ov, 0, sizeof block.ov);
    block.op = this;
}

IoOperation* IoOperation::from_overlapped(void* ov) {
    return static_cast<Block*>(ov)->op;
}

IoService::IoService() : outstanding_(0), running_(false) {}

IoService::~IoService() { stop(); }

Error IoService::start(unsigned threads) {
    if (running_) {
        return Error(ErrorCode::invalid_argument, "the I/O service is already running");
    }
    port_.reset(CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 0));
    if (!port_.valid()) {
        return last_os_error(ErrorCode::internal, "cannot create the completion port");
    }
    running_ = true;
    for (unsigned i = 0; i < (threads == 0 ? 1u : threads); ++i) {
        threads_.push_back(std::thread([this]() { worker(); }));
    }
    return Error::success();
}

void IoService::stop(unsigned wait_ms) {
    if (!running_) {
        return;
    }
    const ULONGLONG end = GetTickCount64() + wait_ms;
    while (outstanding_ > 0 && GetTickCount64() < end) {
        Sleep(1);
    }
    running_ = false;
    for (std::size_t i = 0; i < threads_.size(); ++i) {
        PostQueuedCompletionStatus(port_.get(), 0, kQuitKey, nullptr);
    }
    for (std::thread& t : threads_) {
        t.join();
    }
    threads_.clear();
    // Operations still outstanding after the wait (an owner did not close
    // its socket) stay with Windows; they are not freed here, because
    // Windows may still write to them.
    port_.reset();
}

Error IoService::attach(std::uintptr_t socket) {
    if (CreateIoCompletionPort(reinterpret_cast<HANDLE>(socket), port_.get(), 0, 0) == nullptr) {
        return last_os_error(ErrorCode::internal, "cannot attach the socket to the completion port");
    }
    return Error::success();
}

void IoService::post(std::function<void()> fn) {
    if (!running_) {
        return;
    }
    std::unique_ptr<PostedCall> call(new PostedCall(std::move(fn)));
    begin_operation();
    if (PostQueuedCompletionStatus(port_.get(), 0, 0,
                                   static_cast<LPOVERLAPPED>(call->overlapped()))) {
        call.release();  // owned by the completion port until a worker takes it
    } else {
        end_operation();
    }
}

void IoService::worker() {
    for (;;) {
        DWORD bytes = 0;
        ULONG_PTR key = 0;
        LPOVERLAPPED ov = nullptr;
        const BOOL ok = GetQueuedCompletionStatus(port_.get(), &bytes, &key, &ov, INFINITE);
        if (ov == nullptr) {
            if (key == kQuitKey || !ok) {
                return;
            }
            continue;
        }
        const DWORD error = ok ? 0 : GetLastError();
        std::unique_ptr<IoOperation> op(IoOperation::from_overlapped(ov));
        op->complete(bytes, error);
        op.reset();
        end_operation();
    }
}

}  // namespace transport
}  // namespace spancom
