// Test programs only: on a crash, print the exception and the stack with
// function names and lines (from the program's debug-information file), so
// that an intermittent crash in a test run leaves a usable trace.
#pragma once

#include <windows.h>
#include <dbghelp.h>

#include <cstdio>

namespace spancom {
namespace test {

inline LONG WINAPI print_crash(EXCEPTION_POINTERS* info) {
    std::printf("\n*** CRASH: exception 0x%08lX at %p (thread %lu)\n",
                info->ExceptionRecord->ExceptionCode, info->ExceptionRecord->ExceptionAddress,
                GetCurrentThreadId());
    HANDLE process = GetCurrentProcess();
    HANDLE thread = GetCurrentThread();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(process, nullptr, TRUE);
    CONTEXT ctx = *info->ContextRecord;
    STACKFRAME64 frame = {};
#if defined(_M_X64)
    const DWORD machine = IMAGE_FILE_MACHINE_AMD64;
    frame.AddrPC.Offset = ctx.Rip;
    frame.AddrFrame.Offset = ctx.Rbp;
    frame.AddrStack.Offset = ctx.Rsp;
#else
    const DWORD machine = IMAGE_FILE_MACHINE_I386;
    frame.AddrPC.Offset = ctx.Eip;
    frame.AddrFrame.Offset = ctx.Ebp;
    frame.AddrStack.Offset = ctx.Esp;
#endif
    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Mode = AddrModeFlat;
    for (int i = 0; i < 40; ++i) {
        if (!StackWalk64(machine, process, thread, &frame, &ctx, nullptr,
                         SymFunctionTableAccess64, SymGetModuleBase64, nullptr) ||
            frame.AddrPC.Offset == 0) {
            break;
        }
        char buf[sizeof(SYMBOL_INFO) + 512] = {};
        SYMBOL_INFO* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 511;
        DWORD64 disp = 0;
        IMAGEHLP_LINE64 line = {};
        line.SizeOfStruct = sizeof line;
        DWORD line_disp = 0;
        const bool named = SymFromAddr(process, frame.AddrPC.Offset, &disp, sym) != FALSE;
        const bool lined =
            SymGetLineFromAddr64(process, frame.AddrPC.Offset, &line_disp, &line) != FALSE;
        std::printf("  #%02d %s", i, named ? sym->Name : "?");
        if (lined) {
            std::printf("  %s(%lu)", line.FileName, line.LineNumber);
        }
        std::printf("\n");
    }
    std::fflush(stdout);
    return EXCEPTION_EXECUTE_HANDLER;
}

inline void install_crash_trace() { SetUnhandledExceptionFilter(print_crash); }

}  // namespace test
}  // namespace spancom
