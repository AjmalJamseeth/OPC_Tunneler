#include "core/unique_handle.h"

#include <windows.h>

namespace spancom {

UniqueHandle::UniqueHandle(void* handle) : handle_(nullptr) { reset(handle); }

UniqueHandle& UniqueHandle::operator=(UniqueHandle&& other) noexcept {
    if (this != &other) {
        reset(other.release());
    }
    return *this;
}

void UniqueHandle::reset(void* handle) {
    if (handle_ != nullptr) {
        ::CloseHandle(handle_);
    }
    handle_ = (handle == INVALID_HANDLE_VALUE) ? nullptr : handle;
}

}  // namespace spancom
