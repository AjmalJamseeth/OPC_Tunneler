#include "service/crash.h"

#include <windows.h>
#include <dbghelp.h>

#include <csignal>
#include <cstdlib>
#include <cwchar>
#include <map>
#include <string>

namespace spancom {
namespace service {
namespace crash {

namespace {

// Fixed storage: the crash handler must not depend on the heap.
wchar_t g_folder[MAX_PATH] = {};
volatile LONG g_writing = 0;

std::wstring dump_name(const wchar_t* folder, const char* tag) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t name[MAX_PATH] = {};
    std::swprintf(name, MAX_PATH, L"%ls\\spancom-%hs-%04u%02u%02u-%02u%02u%02u-%lu.dmp", folder,
                  tag, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
                  GetCurrentProcessId());
    return name;
}

std::wstring write(const wchar_t* folder, const char* tag, EXCEPTION_POINTERS* info) {
    if (folder[0] == L'\0' || InterlockedExchange(&g_writing, 1) != 0) {
        return std::wstring();  // no folder, or a dump is being written already
    }
    const std::wstring path = dump_name(folder, tag);
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        InterlockedExchange(&g_writing, 0);
        return std::wstring();
    }
    MINIDUMP_EXCEPTION_INFORMATION mei = {};
    mei.ThreadId = GetCurrentThreadId();
    mei.ExceptionPointers = info;
    mei.ClientPointers = FALSE;
    const BOOL ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file,
                                      MiniDumpNormal, info != nullptr ? &mei : nullptr, nullptr,
                                      nullptr);
    CloseHandle(file);
    InterlockedExchange(&g_writing, 0);
    if (!ok) {
        DeleteFileW(path.c_str());
        return std::wstring();
    }
    return path;
}

LONG WINAPI on_unhandled(EXCEPTION_POINTERS* info) {
    write(g_folder, "crash", info);
    return EXCEPTION_EXECUTE_HANDLER;  // ends the process with the exception code
}

// The C run-time's own failure paths end the process without the exception
// filter: turn them into a dump first.
void on_invalid_parameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {
    write(g_folder, "invalid-parameter", nullptr);
    TerminateProcess(GetCurrentProcess(), 0xC000000Du);  // STATUS_INVALID_PARAMETER
}

void on_purecall() {
    write(g_folder, "pure-call", nullptr);
    TerminateProcess(GetCurrentProcess(), 0xC0000025u);  // STATUS_NONCONTINUABLE_EXCEPTION
}

void on_abort(int) {
    write(g_folder, "abort", nullptr);
    TerminateProcess(GetCurrentProcess(), 3);
}

}  // namespace

void install(const std::wstring& folder) {
    wcsncpy_s(g_folder, MAX_PATH, folder.c_str(), _TRUNCATE);
    prune(folder, kKeepDumps - 1);  // room for the next one
    SetUnhandledExceptionFilter(&on_unhandled);
    _set_invalid_parameter_handler(&on_invalid_parameter);
    _set_purecall_handler(&on_purecall);
    std::signal(SIGABRT, &on_abort);
}

std::wstring write_dump(const std::wstring& folder, const char* tag) {
    prune(folder, kKeepDumps - 1);
    return write(folder.c_str(), tag, nullptr);
}

void prune(const std::wstring& folder, unsigned keep) {
    // Oldest first, by last-write time.
    std::multimap<ULONGLONG, std::wstring> found;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((folder + L"\\spancom-*.dmp").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        return;
    }
    do {
        const ULONGLONG t = (static_cast<ULONGLONG>(fd.ftLastWriteTime.dwHighDateTime) << 32) |
                            fd.ftLastWriteTime.dwLowDateTime;
        found.insert(std::make_pair(t, folder + L"\\" + fd.cFileName));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    while (found.size() > keep) {
        DeleteFileW(found.begin()->second.c_str());
        found.erase(found.begin());
    }
}

}  // namespace crash
}  // namespace service
}  // namespace spancom
