// Owner of a Windows kernel handle (file, event, thread, process). Closes it
// in the destructor; movable, not copyable. Keeps <windows.h> out of headers.
#pragma once

namespace spancom {

class UniqueHandle {
public:
    UniqueHandle() : handle_(nullptr) {}
    // Takes ownership. INVALID_HANDLE_VALUE and null both mean "no handle".
    explicit UniqueHandle(void* handle);
    ~UniqueHandle() { reset(); }
    UniqueHandle(UniqueHandle&& other) noexcept : handle_(other.handle_) { other.handle_ = nullptr; }
    UniqueHandle& operator=(UniqueHandle&& other) noexcept;
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    bool valid() const { return handle_ != nullptr; }
    void* get() const { return handle_; }
    void reset(void* handle = nullptr);
    void* release() {
        void* h = handle_;
        handle_ = nullptr;
        return h;
    }

private:
    void* handle_;
};

}  // namespace spancom
