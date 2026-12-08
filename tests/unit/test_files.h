// File helpers for tests: a temporary folder removed afterwards, whole-file
// read and write. Test code only.
#pragma once

#include <windows.h>

#include <string>

namespace spancom {
namespace test {

inline bool exists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

inline std::string read_all(const std::wstring& path) {
    std::string out;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE |
                           FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return out;
    }
    char buf[4096];
    DWORD got = 0;
    while (ReadFile(h, buf, sizeof buf, &got, nullptr) && got > 0) {
        out.append(buf, got);
    }
    CloseHandle(h);
    return out;
}

inline bool write_all(const std::wstring& path, const std::string& bytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD put = 0;
    const BOOL ok = WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &put, nullptr);
    CloseHandle(h);
    return ok && put == bytes.size();
}

// A new empty folder under %TEMP%; it and its files are deleted when the
// object goes out of scope (one level deep, which is all the tests need).
class TempDir {
public:
    TempDir() {
        wchar_t base[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, base);
        for (unsigned i = 0; i < 1000; ++i) {
            path_ = std::wstring(base) + L"spancom-test-" +
                    std::to_wstring(GetCurrentProcessId()) + L"-" +
                    std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(i);
            if (CreateDirectoryW(path_.c_str(), nullptr)) {
                return;
            }
        }
        path_.clear();
    }
    ~TempDir() {
        if (path_.empty()) {
            return;
        }
        WIN32_FIND_DATAW fd;
        HANDLE f = FindFirstFileW((path_ + L"\\*").c_str(), &fd);
        if (f != INVALID_HANDLE_VALUE) {
            do {
                const std::wstring name = fd.cFileName;
                if (name != L"." && name != L"..") {
                    DeleteFileW((path_ + L"\\" + name).c_str());
                }
            } while (FindNextFileW(f, &fd));
            FindClose(f);
        }
        RemoveDirectoryW(path_.c_str());
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    const std::wstring& path() const { return path_; }

private:
    std::wstring path_;
};

}  // namespace test
}  // namespace spancom
