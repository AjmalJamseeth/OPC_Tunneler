// Setup program (M-15, WP-5.2; ADR-0045).
#include "setup/setup.h"

#include <windows.h>
#include <objbase.h>
#include <shlobj.h>

#include <algorithm>
#include <cwctype>

#include "core/config.h"
#include "core/config_store.h"
#include "core/text.h"
#include "core/version.h"

namespace spancom {
namespace setup {

namespace {

const wchar_t* const kServiceName = L"SpanComTunneler";  // as service_control.h names it
const wchar_t* const kShortcutName = L"SpanCOM OPC Tunneler.lnk";

std::uint32_t get16(const std::string& s, std::size_t at) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(s[at])) |
           static_cast<std::uint32_t>(static_cast<unsigned char>(s[at + 1])) << 8;
}

std::uint32_t get32(const std::string& s, std::size_t at) { return get16(s, at) | get16(s, at + 2) << 16; }

// A name that stays inside the target folder.
bool safe_name(const std::string& n) {
    if (n.empty() || n.size() > 200 || n[0] == '/' || n[0] == '\\') return false;
    if (n.find(':') != std::string::npos || n.find('\\') != std::string::npos) return false;
    std::size_t pos = 0;
    while (pos <= n.size()) {
        std::size_t end = n.find('/', pos);
        if (end == std::string::npos) end = n.size();
        const std::string part = n.substr(pos, end - pos);
        if (part.empty() || part == "." || part == "..") return false;
        pos = end + 1;
    }
    return true;
}

std::wstring native(const std::string& name) {
    std::wstring w = from_utf8(name);
    std::replace(w.begin(), w.end(), L'/', L'\\');
    return w;
}

std::wstring upper(std::wstring s) {
    for (wchar_t& c : s) c = static_cast<wchar_t>(std::towupper(c));
    return s;
}

bool exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

std::wstring folder_of(const std::wstring& p) {
    const std::size_t s = p.find_last_of(L'\\');
    return s == std::wstring::npos ? std::wstring() : p.substr(0, s);
}

// Creates a folder and its parents.
bool make_folders(const std::wstring& p) {
    if (p.empty() || exists(p)) return true;
    const std::wstring parent = folder_of(p);
    if (!parent.empty() && parent != p && !make_folders(parent)) return false;
    return CreateDirectoryW(p.c_str(), nullptr) != 0 || GetLastError() == ERROR_ALREADY_EXISTS;
}

std::wstring known_folder(int csidl) {
    wchar_t buf[MAX_PATH] = {};
    if (SHGetFolderPathW(nullptr, csidl, nullptr, SHGFP_TYPE_CURRENT, buf) != S_OK) return std::wstring();
    return buf;
}

// ---- registry

HKEY entry_root(const Options& o) { return o.test_reg ? HKEY_CURRENT_USER : HKEY_LOCAL_MACHINE; }

std::wstring entry_text(const Options& o, const wchar_t* name) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(entry_root(o), kUninstallKey, 0, KEY_READ, &k) != ERROR_SUCCESS) return std::wstring();
    wchar_t buf[2048] = {};
    DWORD type = 0;
    DWORD size = sizeof buf - sizeof(wchar_t);
    std::wstring out;
    if (RegQueryValueExW(k, name, nullptr, &type, reinterpret_cast<BYTE*>(buf), &size) == ERROR_SUCCESS &&
        type == REG_SZ) {
        out = buf;
    }
    RegCloseKey(k);
    return out;
}

bool set_text(HKEY k, const wchar_t* name, const std::wstring& v) {
    return RegSetValueExW(k, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(v.c_str()),
                          static_cast<DWORD>((v.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

bool set_number(HKEY k, const wchar_t* name, DWORD v) {
    return RegSetValueExW(k, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof v) == ERROR_SUCCESS;
}

// ---- the service, through the Service Control Manager (read only)

bool service_exists(bool* running) {
    *running = false;
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (scm == nullptr) return false;
    SC_HANDLE s = OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS);
    bool found = s != nullptr;
    if (s != nullptr) {
        SERVICE_STATUS st = {};
        if (QueryServiceStatus(s, &st)) *running = st.dwCurrentState != SERVICE_STOPPED;
        CloseServiceHandle(s);
    }
    CloseServiceHandle(scm);
    return found;
}

// Runs the installed spancom.exe with the arguments; its output goes into
// the report.
int run_product(const std::wstring& exe, const std::wstring& args, Report* r, bool hide_args = false) {
    SECURITY_ATTRIBUTES sa = {};
    sa.nLength = sizeof sa;
    sa.bInheritHandle = TRUE;
    HANDLE rd = nullptr;
    HANDLE wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return -1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi = {};
    const BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                                   &pi);
    CloseHandle(wr);
    if (!ok) {
        CloseHandle(rd);
        r->lines.push_back("cannot run " + to_utf8(exe) + " (Windows error " + std::to_string(GetLastError()) + ")");
        return -1;
    }
    std::string out;
    char buf[4096];
    DWORD got = 0;
    while (ReadFile(rd, buf, sizeof buf, &got, nullptr) && got > 0) {
        if (out.size() < 64u * 1024u) out.append(buf, got);
    }
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, 120000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    r->lines.push_back("spancom " + (hide_args ? std::string("service install ...") : to_utf8(args)) + " -> " +
                       std::to_string(code));
    std::size_t s = 0;
    while (s < out.size()) {
        std::size_t e = out.find('\n', s);
        if (e == std::string::npos) e = out.size();
        std::string line = out.substr(s, e - s);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) r->lines.push_back("  " + line);
        s = e + 1;
    }
    return static_cast<int>(code);
}

std::wstring quoted(const std::wstring& s) { return L"\"" + s + L"\""; }

// ---- the list of installed files (install.lst, one name per line)

std::vector<std::string> read_manifest(const std::wstring& dir) {
    std::vector<std::string> out;
    Result<std::string> t = config::read_file(dir + L"\\" + kManifestName, 64u * 1024u);
    if (!t.ok()) return out;
    std::size_t s = 0;
    const std::string& text = t.value();
    while (s < text.size()) {
        std::size_t e = text.find('\n', s);
        if (e == std::string::npos) e = text.size();
        std::string line = text.substr(s, e - s);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (safe_name(line)) out.push_back(line);
        s = e + 1;
    }
    return out;
}

// Removes the folder if it is empty, and its parents up to (not including)
// stop when they become empty.
void remove_empty(const std::wstring& folder, const std::wstring& stop) {
    std::wstring f = folder;
    while (!f.empty() && f != stop && RemoveDirectoryW(f.c_str())) f = folder_of(f);
}

bool create_shortcut(const std::wstring& link, const std::wstring& target, const std::wstring& dir) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool ok = false;
    IShellLinkW* sl = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                   reinterpret_cast<void**>(&sl))) &&
        sl != nullptr) {
        sl->SetPath(target.c_str());
        sl->SetWorkingDirectory(dir.c_str());
        sl->SetDescription(L"SpanCOM OPC Tunneler configuration");
        IPersistFile* pf = nullptr;
        if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&pf))) && pf != nullptr) {
            ok = SUCCEEDED(pf->Save(link.c_str(), TRUE));
            pf->Release();
        }
        sl->Release();
    }
    if (SUCCEEDED(init)) CoUninitialize();
    return ok;
}

// Deletes a folder tree (the data folder's own sub-folders only).
void remove_tree(const std::wstring& p) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((p + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..") continue;
            const std::wstring full = p + L"\\" + name;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                remove_tree(full);
            } else {
                SetFileAttributesW(full.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(full.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(p.c_str());
}

// A folder that must never be removed whole: a drive root, or a short path.
bool too_wide(const std::wstring& p) { return p.size() < 6 || p.find(L'\\') == std::wstring::npos; }

}  // namespace

std::uint32_t crc32(const std::string& bytes) {
    static std::uint32_t table[256];
    static bool made = false;
    if (!made) {
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        made = true;
    }
    std::uint32_t c = 0xFFFFFFFFu;
    for (char ch : bytes) c = table[(c ^ static_cast<unsigned char>(ch)) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

Result<std::vector<PackedFile>> read_zip(const std::string& z) {
    const Error damaged(ErrorCode::validation_error, "the payload is damaged");
    if (z.size() < 22) return Error(ErrorCode::validation_error, "the payload is empty or cut short");
    // The end-of-central-directory record (no ZIP comment is written).
    std::size_t eocd = std::string::npos;
    for (std::size_t i = z.size() - 22 + 1; i-- > 0 && z.size() - i <= 22 + 0xFFFF;) {
        if (get32(z, i) == 0x06054b50u) {
            eocd = i;
            break;
        }
    }
    if (eocd == std::string::npos) return Error(ErrorCode::validation_error, "the payload is cut short (no directory)");
    const std::uint32_t count = get16(z, eocd + 10);
    const std::uint32_t cd_size = get32(z, eocd + 12);
    const std::uint32_t cd_at = get32(z, eocd + 16);
    if (count > kMaxEntries || static_cast<std::uint64_t>(cd_at) + cd_size > eocd) return damaged;
    std::vector<PackedFile> out;
    std::size_t p = cd_at;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (p + 46 > eocd || get32(z, p) != 0x02014b50u) return damaged;
        const std::uint32_t method = get16(z, p + 10);
        const std::uint32_t crc = get32(z, p + 16);
        const std::uint32_t csize = get32(z, p + 20);
        const std::uint32_t usize = get32(z, p + 24);
        const std::uint32_t nlen = get16(z, p + 28);
        const std::uint32_t elen = get16(z, p + 30);
        const std::uint32_t clen = get16(z, p + 32);
        const std::uint32_t local = get32(z, p + 42);
        if (p + 46 + nlen + elen + clen > eocd) return damaged;
        PackedFile f;
        f.name = z.substr(p + 46, nlen);
        p += 46 + nlen + elen + clen;
        if (method != 0 || csize != usize) return Error(ErrorCode::validation_error, f.name + ": not a stored entry");
        if (!safe_name(f.name)) return Error(ErrorCode::validation_error, "the payload names an unsafe path: " + f.name);
        if (static_cast<std::uint64_t>(local) + 30 > cd_at || get32(z, local) != 0x04034b50u) return damaged;
        const std::size_t data = local + 30 + get16(z, local + 26) + get16(z, local + 28);
        if (static_cast<std::uint64_t>(data) + usize > cd_at) return damaged;
        f.data = z.substr(data, usize);
        if (crc32(f.data) != crc) {
            return Error(ErrorCode::validation_error, f.name + ": the check sum does not match (the payload is damaged)");
        }
        out.push_back(std::move(f));
    }
    return out;
}

Result<std::string> own_payload() {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(10));  // RT_RCDATA
    HGLOBAL g = res != nullptr ? LoadResource(nullptr, res) : nullptr;
    const void* p = g != nullptr ? LockResource(g) : nullptr;
    const DWORD size = res != nullptr ? SizeofResource(nullptr, res) : 0;
    if (p == nullptr || size == 0) return Error(ErrorCode::not_found, "this setup program carries no files");
    return std::string(static_cast<const char*>(p), size);
}

std::string usage_text() {
    return "SpanCOM OPC Tunneler setup\n"
           "  spancom-setup.exe [/S] [/D=<folder>] [/CONFIG=<file>] [/ACCOUNT=<name> [/PASSWORD=<pw>]]\n"
           "                    [/NOSERVICE] [/DATA=<folder>] [/LOG=<file>]\n"
           "  spancom-setup.exe /PORTABLE /D=<folder> [/S]   (unpack only: no service, no entries)\n"
           "  spancom-setup.exe /UNINSTALL [/S] [/KEEPDATA]  (silently, the data folder is removed unless /KEEPDATA)\n"
           "Exit codes: 0 done, 1 failed, 2 wrong switches, 3 done, a file goes at the next restart of Windows.\n";
}

bool parse_switches(const std::vector<std::wstring>& args, Options* out, std::string* problem) {
    Options o;
    bool uninstall = false;
    bool portable = false;
    for (const std::wstring& a : args) {
        const std::size_t eq = a.find(L'=');
        const std::wstring key = upper(a.substr(0, eq));
        const std::wstring value = eq == std::wstring::npos ? std::wstring() : a.substr(eq + 1);
        const bool with_value = eq != std::wstring::npos;
        std::wstring* target = nullptr;
        if (key == L"/S" && !with_value) {
            o.silent = true;
        } else if (key == L"/NOSERVICE" && !with_value) {
            o.no_service = true;
        } else if (key == L"/KEEPDATA" && !with_value) {
            o.keep_data = true;
        } else if (key == L"/TESTREG" && !with_value) {
            o.test_reg = true;
        } else if (key == L"/UNINSTALL" && !with_value) {
            uninstall = true;
        } else if (key == L"/PORTABLE" && !with_value) {
            portable = true;
        } else if (key == L"/D") {
            target = &o.dir;
        } else if (key == L"/CONFIG") {
            target = &o.config;
        } else if (key == L"/ACCOUNT") {
            target = &o.account;
        } else if (key == L"/PASSWORD") {
            target = &o.password;
        } else if (key == L"/DATA") {
            target = &o.data;
        } else if (key == L"/MENU") {
            target = &o.menu;
        } else if (key == L"/LOG") {
            target = &o.log;
        } else {
            *problem = "unknown switch: " + to_utf8(a);
            return false;
        }
        if (target != nullptr) {
            if (!with_value || value.empty()) {
                *problem = to_utf8(key) + "= needs a value";
                return false;
            }
            *target = value;
        }
    }
    if (uninstall && portable) {
        *problem = "/UNINSTALL and /PORTABLE do not go together";
        return false;
    }
    if (portable && o.dir.empty()) {
        *problem = "/PORTABLE needs /D=<folder>";
        return false;
    }
    if (o.keep_data && !uninstall) {
        *problem = "/KEEPDATA goes with /UNINSTALL only";
        return false;
    }
    if (!o.password.empty() && o.account.empty()) {
        *problem = "/PASSWORD needs /ACCOUNT";
        return false;
    }
    if (uninstall && !o.config.empty()) {
        *problem = "/CONFIG does not go with /UNINSTALL";
        return false;
    }
    o.mode = uninstall ? Options::Mode::uninstall : portable ? Options::Mode::portable : Options::Mode::install;
    *out = o;
    return true;
}

std::wstring default_folder() { return known_folder(CSIDL_PROGRAM_FILES) + L"\\" + kProductName; }
std::wstring default_data_folder() { return known_folder(CSIDL_COMMON_APPDATA) + L"\\" + kProductName; }
std::wstring default_menu_folder() { return known_folder(CSIDL_COMMON_PROGRAMS); }

bool elevated() {
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    PSID admins = nullptr;
    if (!AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0,
                                  &admins)) {
        return false;
    }
    BOOL member = FALSE;
    if (!CheckTokenMembership(nullptr, admins, &member)) member = FALSE;
    FreeSid(admins);
    return member != FALSE;
}

Report install(const Options& o, const std::string& payload, const std::wstring& self) {
    Report r;
    auto fail = [&r](const std::string& why) {
        r.lines.push_back(why);
        r.code = kFailed;
        return r;
    };
    const bool portable = o.mode == Options::Mode::portable;
    const std::string version = version::number();
    // The configuration first: a broken file installs nothing (CFG-009).
    std::string config_text;
    if (!o.config.empty()) {
        Result<std::string> t = config::read_file(o.config, 4u << 20);
        if (!t.ok()) return fail("the configuration file " + to_utf8(o.config) + " cannot be read: " + t.error().to_string() + "; nothing was installed");
        config::Config c;
        config::ConfigError ce;
        if (!config::parse(t.value(), &c, &ce)) {
            return fail("the configuration file " + to_utf8(o.config) + " is refused: " + ce.to_string() +
                        "; nothing was installed");
        }
        config_text = t.value();
    }
    Result<std::vector<PackedFile>> files = read_zip(payload);
    if (!files.ok()) return fail("the setup program is damaged: " + files.error().message() + "; nothing was installed");

    const std::wstring before = portable ? std::wstring() : entry_text(o, L"DisplayVersion");
    std::wstring dir = o.dir;
    if (dir.empty() && !portable) dir = entry_text(o, L"InstallLocation");
    if (dir.empty()) dir = default_folder();
    std::wstring data = o.data;
    if (data.empty() && !portable) data = entry_text(o, L"DataFolder");
    std::wstring menu = o.menu.empty() ? entry_text(o, L"MenuFolder") : o.menu;
    if (menu.empty()) menu = default_menu_folder();
    if (portable) {
        r.lines.push_back("unpacking version " + version + " into " + to_utf8(dir) + " (portable: no service, no entries)");
    } else if (!before.empty()) {
        r.lines.push_back("upgrading from version " + to_utf8(before) + " to " + version + " in " + to_utf8(dir));
    } else {
        r.lines.push_back("installing version " + version + " into " + to_utf8(dir));
    }
    const std::wstring exe = dir + L"\\spancom.exe";
    std::wstring data_arg = data.empty() ? std::wstring() : L" --data " + quoted(data);

    // An upgrade stops the running service before its program is replaced.
    bool had_service = false;
    bool was_running = false;
    if (!portable && !o.no_service) had_service = service_exists(&was_running);
    if (was_running && exists(exe)) run_product(exe, L"service stop", &r);

    if (!make_folders(dir)) return fail("cannot create the folder " + to_utf8(dir) + " (Windows error " + std::to_string(GetLastError()) + ")");
    const std::vector<std::string> old = read_manifest(dir);
    std::string manifest;
    for (const PackedFile& f : files.value()) {
        const std::wstring path = dir + L"\\" + native(f.name);
        if (!make_folders(folder_of(path))) return fail("cannot create the folder for " + f.name);
        const Error e = config::write_file_atomic(path, f.data, std::wstring());
        if (!e.ok()) {
            return fail(to_utf8(path) + " cannot be written (is the program running? close the configuration tool "
                        "and stop the service, then try again): " + e.to_string());
        }
        manifest += f.name + "\n";
    }
    r.lines.push_back(std::to_string(files.value().size()) + " file(s) written");
    // Files of the older version that this one no longer has.
    for (const std::string& n : old) {
        if (manifest.find(n + "\n") == 0 || manifest.find("\n" + n + "\n") != std::string::npos) continue;
        const std::wstring path = dir + L"\\" + native(n);
        if (DeleteFileW(path.c_str())) {
            r.lines.push_back("removed (no longer part of the product): " + n);
            remove_empty(folder_of(path), dir);
        }
    }
    Error e = config::write_file_atomic(dir + L"\\" + kManifestName, manifest, std::wstring());
    if (!e.ok()) return fail("the list of installed files cannot be written: " + e.to_string());

    if (!portable) {
        const std::wstring uninstaller = dir + L"\\" + kSetupName;
        if (_wcsicmp(self.c_str(), uninstaller.c_str()) != 0 && !CopyFileW(self.c_str(), uninstaller.c_str(), FALSE)) {
            return fail("the uninstaller cannot be written (Windows error " + std::to_string(GetLastError()) + ")");
        }
        HKEY k = nullptr;
        if (RegCreateKeyExW(entry_root(o), kUninstallKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) !=
            ERROR_SUCCESS) {
            return fail("the \"Programs and Features\" entry cannot be written");
        }
        const std::wstring extra = o.test_reg ? L" /TESTREG" : L"";
        std::uint64_t bytes = 0;
        for (const PackedFile& f : files.value()) bytes += f.data.size();
        bool ok = set_text(k, L"DisplayName", kProductName) && set_text(k, L"DisplayVersion", from_utf8(version)) &&
                  set_text(k, L"Publisher", L"SpanCOM") && set_text(k, L"InstallLocation", dir) &&
                  set_text(k, L"DataFolder", data.empty() ? default_data_folder() : data) &&
                  set_text(k, L"MenuFolder", menu) &&
                  set_text(k, L"DisplayIcon", dir + L"\\spancom-cfg.exe") &&
                  set_text(k, L"UninstallString", quoted(uninstaller) + L" /UNINSTALL" + extra) &&
                  set_text(k, L"QuietUninstallString", quoted(uninstaller) + L" /UNINSTALL /S" + extra) &&
                  set_number(k, L"NoModify", 1) && set_number(k, L"NoRepair", 1) &&
                  set_number(k, L"EstimatedSize", static_cast<DWORD>(bytes / 1024u));
        RegCloseKey(k);
        if (!ok) return fail("the \"Programs and Features\" entry cannot be written");
        if (make_folders(menu) &&
            create_shortcut(menu + L"\\" + kShortcutName, dir + L"\\spancom-cfg.exe", dir)) {
            r.lines.push_back("Start-menu entry: " + to_utf8(menu + L"\\" + kShortcutName));
        } else {
            r.lines.push_back("the Start-menu entry could not be made (the tool is " + to_utf8(dir) + "\\spancom-cfg.exe)");
        }
    }
    // The data folder (configuration, identity, licence, logs): made here, so
    // that the configuration can be imported before the service first runs.
    if (!portable || !config_text.empty()) {
        const std::wstring d = data.empty() ? default_data_folder() : data;
        if (!make_folders(d)) return fail("cannot create the data folder " + to_utf8(d));
    }
    if (!config_text.empty()) {
        if (run_product(exe, L"config import --file " + quoted(o.config) + data_arg, &r) != 0) {
            return fail("the configuration file was not imported (see above); the programs are installed");
        }
    }
    if (!portable && !o.no_service) {
        if (!had_service) {
            std::wstring args = L"service install" + data_arg;
            if (!o.account.empty()) args += L" --account " + quoted(o.account);
            if (!o.password.empty()) args += L" --password " + quoted(o.password);
            if (run_product(exe, args, &r, true) != 0) return fail("the service was not installed (see above)");
        }
        const std::wstring cfg = (data.empty() ? default_data_folder() : data) + L"\\config.json";
        if (was_running || (!had_service && exists(cfg))) {
            if (run_product(exe, L"service start", &r) != 0) return fail("the service did not start (see above)");
        } else if (!exists(cfg)) {
            r.lines.push_back("the service starts once a configuration exists (spancom-cfg.exe, or spancom config import)");
        }
    }
    r.lines.push_back("done");
    return r;
}

Report uninstall(const Options& o, const std::wstring& self) {
    Report r;
    std::wstring dir = o.dir.empty() ? entry_text(o, L"InstallLocation") : o.dir;
    if (dir.empty() && exists(folder_of(self) + L"\\" + kManifestName)) dir = folder_of(self);
    if (dir.empty() || !exists(dir + L"\\" + kManifestName)) {
        r.lines.push_back("no installation of SpanCOM OPC Tunneler found");
        r.code = kFailed;
        return r;
    }
    std::wstring data = o.data.empty() ? entry_text(o, L"DataFolder") : o.data;
    if (data.empty()) data = default_data_folder();
    std::wstring menu = o.menu.empty() ? entry_text(o, L"MenuFolder") : o.menu;
    if (menu.empty()) menu = default_menu_folder();
    r.lines.push_back("removing SpanCOM OPC Tunneler from " + to_utf8(dir));
    const std::wstring exe = dir + L"\\spancom.exe";
    // Out of the folder, so that it can be removed.
    wchar_t temp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, temp);
    SetCurrentDirectoryW(temp);

    bool running = false;
    if (!o.no_service && service_exists(&running) && exists(exe)) {
        if (running) run_product(exe, L"service stop", &r);
        run_product(exe, L"service remove --data " + quoted(data), &r);
    }
    // The data folder: only its known contents, then the folder if empty.
    if (o.keep_data) {
        r.lines.push_back("kept: " + to_utf8(data));
    } else if (!too_wide(data) && exists(data)) {
        for (const wchar_t* f : {L"config.json", L"config.json.bak", L"licence.lic"}) DeleteFileW((data + L"\\" + f).c_str());
        for (const wchar_t* f : {L"identity", L"data"}) remove_tree(data + L"\\" + f);
        RemoveDirectoryW(data.c_str());
        r.lines.push_back(exists(data) ? "the data folder holds other files and was left: " + to_utf8(data)
                                       : "removed: " + to_utf8(data));
    }
    DeleteFileW((menu + L"\\" + kShortcutName).c_str());
    // The programs.
    for (const std::string& n : read_manifest(dir)) {
        const std::wstring path = dir + L"\\" + native(n);
        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(path.c_str());
        remove_empty(folder_of(path), dir);
    }
    DeleteFileW((dir + L"\\" + kManifestName).c_str());
    const std::wstring uninstaller = dir + L"\\" + kSetupName;
    if (_wcsicmp(self.c_str(), uninstaller.c_str()) == 0) {
        // A running program cannot be deleted, but it can be moved on its
        // volume; the moved copy goes at the next restart.
        const std::wstring away =
            std::wstring(temp) + L"spancom-setup-removed-" + std::to_wstring(GetCurrentProcessId()) + L".exe";
        if (MoveFileExW(self.c_str(), away.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            MoveFileExW(away.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);  // administrator only; else stays in %TEMP%
        } else {
            MoveFileExW(self.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
            MoveFileExW(dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
            r.code = kRestart;
            r.lines.push_back("the uninstaller and its folder are removed at the next restart of Windows");
        }
    } else {
        DeleteFileW(uninstaller.c_str());
    }
    RemoveDirectoryW(dir.c_str());
    if (exists(dir) && r.code != kRestart) r.lines.push_back("the folder holds files of your own and was left: " + to_utf8(dir));
    RegDeleteKeyW(entry_root(o), kUninstallKey);
    r.lines.push_back("done");
    return r;
}

}  // namespace setup
}  // namespace spancom
