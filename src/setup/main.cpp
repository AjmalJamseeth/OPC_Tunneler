// spancom-setup.exe (M-15, WP-5.2, ADR-0045): installs, upgrades, removes or
// unpacks the build it carries. See setup.h and usage_text() for the switches.
#include <windows.h>
#include <shellapi.h>

#include <string>
#include <vector>

#include "core/config_store.h"
#include "core/text.h"
#include "core/version.h"
#include "setup/setup.h"

namespace st = spancom::setup;

namespace {

std::wstring self_path() {
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return buf;
}

std::wstring default_log() {
    wchar_t temp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, temp);
    return std::wstring(temp) + L"spancom-setup.log";
}

void write_log(const std::wstring& path, const std::vector<std::string>& lines, int code) {
    std::string text;
    for (const std::string& l : lines) text += l + "\r\n";
    text += "exit code " + std::to_string(code) + "\r\n";
    spancom::config::write_file_atomic(path, text, std::wstring());
}

int message(const std::string& text, UINT flags) {
    return MessageBoxW(nullptr, spancom::from_utf8(text).c_str(), st::kProductName, flags);
}

std::string joined(const std::vector<std::string>& lines) {
    std::string t;
    for (const std::string& l : lines) t += l + "\n";
    return t;
}

// Asks Windows for administrator rights by starting this program again with
// the same switches; returns its exit code.
int run_elevated(const std::wstring& params) {
    const std::wstring self = self_path();
    SHELLEXECUTEINFOW sei = {};
    sei.cbSize = sizeof sei;
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = self.c_str();
    sei.lpParameters = params.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei) || sei.hProcess == nullptr) return st::kFailed;
    WaitForSingleObject(sei.hProcess, INFINITE);
    DWORD code = st::kFailed;
    GetExitCodeProcess(sei.hProcess, &code);
    CloseHandle(sei.hProcess);
    return static_cast<int>(code);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args;
    std::wstring params;  // the switches again, for an elevated start
    for (int i = 1; argv != nullptr && i < argc; ++i) {
        args.push_back(argv[i]);
        params += (params.empty() ? L"" : L" ") + std::wstring(L"\"") + argv[i] + L"\"";
    }
    if (argv != nullptr) LocalFree(argv);

    st::Options o;
    std::string problem;
    if (!st::parse_switches(args, &o, &problem)) {
        bool silent = false;
        for (const std::wstring& a : args) silent = silent || a == L"/S" || a == L"/s";
        // The log goes where /LOG= says, if it can be found.
        std::wstring log = default_log();
        for (const std::wstring& a : args) {
            if (a.size() > 5 && (a.compare(0, 5, L"/LOG=") == 0 || a.compare(0, 5, L"/log=") == 0)) log = a.substr(5);
        }
        write_log(log, {problem, st::usage_text()}, st::kUsage);
        if (!silent) message(problem + "\n\n" + st::usage_text(), MB_OK | MB_ICONERROR);
        return st::kUsage;
    }
    const std::wstring log = o.log.empty() ? default_log() : o.log;
    const bool needs_admin = o.mode != st::Options::Mode::portable && !o.test_reg;
    if (needs_admin && !st::elevated()) {
        if (o.silent) {
            write_log(log, {"administrator rights are needed: run the setup program from an elevated prompt"},
                      st::kFailed);
            return st::kFailed;
        }
        return run_elevated(params);
    }
    const std::string product = std::string("SpanCOM OPC Tunneler ") + spancom::version::number() + " (" +
                                spancom::version::variant() + ")";
    if (o.mode == st::Options::Mode::uninstall) {
        if (!o.silent) {
            if (message("Remove " + product + "?", MB_YESNO | MB_ICONQUESTION) != IDYES) return st::kFailed;
            // PLT-006: the configuration is kept on request; "keep" is the
            // default answer here (ADR-0045 point 4).
            o.keep_data = message("Keep the configuration, node identity, licence and logs for a later "
                                  "installation?\n\nYes: keep them. No: remove them.",
                                  MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON1) == IDYES;
        }
        const st::Report r = st::uninstall(o, self_path());
        write_log(log, r.lines, r.code);
        if (!o.silent) message(joined(r.lines), MB_OK | (r.code == st::kFailed ? MB_ICONERROR : MB_ICONINFORMATION));
        return r.code;
    }
    spancom::Result<std::string> payload = st::own_payload();
    if (!payload.ok()) {
        write_log(log, {payload.error().message()}, st::kFailed);
        if (!o.silent) message(payload.error().message(), MB_OK | MB_ICONERROR);
        return st::kFailed;
    }
    if (!o.silent) {
        const std::wstring where = o.dir.empty() ? st::default_folder() : o.dir;
        if (message((o.mode == st::Options::Mode::portable ? "Unpack " : "Install ") + product + " into\n" +
                        spancom::to_utf8(where) + "?\n\n(Another folder: spancom-setup.exe /D=<folder>.)",
                    MB_YESNO | MB_ICONQUESTION) != IDYES) {
            return st::kFailed;
        }
    }
    const st::Report r = st::install(o, payload.value(), self_path());
    write_log(log, r.lines, r.code);
    if (!o.silent) message(joined(r.lines), MB_OK | (r.code == st::kFailed ? MB_ICONERROR : MB_ICONINFORMATION));
    return r.code;
}
