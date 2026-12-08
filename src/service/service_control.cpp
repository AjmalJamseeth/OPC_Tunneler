#include "service/service_control.h"

#include <windows.h>
#include <ntsecapi.h>

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "core/text.h"

namespace spancom {
namespace service {

namespace {

struct ScHandleCloser {
    void operator()(SC_HANDLE h) const {
        if (h != nullptr) {
            CloseServiceHandle(h);
        }
    }
};
typedef std::unique_ptr<std::remove_pointer<SC_HANDLE>::type, ScHandleCloser> ScHandle;

Error os_error(const std::string& what) {
    const DWORD code = GetLastError();
    if (code == ERROR_ACCESS_DENIED) {
        return Error(ErrorCode::access_denied,
                     what + ": access denied (run the command prompt as administrator)", code);
    }
    return Error(ErrorCode::io_error, what, code);
}

std::wstring own_path() {
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n < buf.size()) {
            return std::wstring(buf.data(), n);
        }
        buf.resize(buf.size() * 2);
    }
}

bool builtin_account(const std::wstring& account) {
    std::wstring a;
    for (wchar_t c : account) {
        a.push_back(static_cast<wchar_t>(towlower(c)));
    }
    return a.empty() || a == L"localsystem" || a == L"nt authority\\localservice" ||
           a == L"nt authority\\networkservice";
}

// "Log on as a service" for a named account (the Service Control Manager
// does not grant it when a service is created through the API).
Error grant_service_logon(const std::wstring& account) {
    BYTE sid_buf[SECURITY_MAX_SID_SIZE] = {};
    DWORD sid_size = sizeof sid_buf;
    wchar_t domain[256] = {};
    DWORD domain_size = 256;
    SID_NAME_USE use;
    if (!LookupAccountNameW(nullptr, account.c_str(), sid_buf, &sid_size, domain, &domain_size,
                            &use)) {
        return os_error("the account " + to_utf8(account) + " was not found");
    }
    LSA_OBJECT_ATTRIBUTES attrs = {};
    LSA_HANDLE policy = nullptr;
    if (LsaOpenPolicy(nullptr, &attrs, POLICY_CREATE_ACCOUNT | POLICY_LOOKUP_NAMES, &policy) != 0) {
        return Error(ErrorCode::access_denied, "cannot open the local security policy");
    }
    wchar_t right[] = L"SeServiceLogonRight";
    LSA_UNICODE_STRING r;
    r.Buffer = right;
    r.Length = static_cast<USHORT>(wcslen(right) * sizeof(wchar_t));
    r.MaximumLength = r.Length + sizeof(wchar_t);
    const NTSTATUS st = LsaAddAccountRights(policy, sid_buf, &r, 1);
    LsaClose(policy);
    if (st != 0) {
        return Error(ErrorCode::access_denied,
                     "cannot grant \"log on as a service\" to " + to_utf8(account),
                     LsaNtStatusToWinError(st));
    }
    return Error::success();
}

}  // namespace

Error install_service(const std::wstring& name, const std::wstring& data,
                      const std::wstring& account, const std::wstring& password,
                      const std::wstring& program) {
    std::wstring command =
        L"\"" + (program.empty() ? own_path() : program) + L"\" service";
    if (!data.empty()) {
        command += L" --data \"" + data + L"\"";
    }
    if (name != kServiceName) {
        command += L" --name \"" + name + L"\"";
    }
    const std::wstring display =
        name == kServiceName ? std::wstring(kDisplayName)
                             : std::wstring(kDisplayName) + L" (" + name + L")";
    if (!builtin_account(account)) {
        const Error e = grant_service_logon(account);
        if (!e.ok()) {
            return e;
        }
    }
    ScHandle scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE));
    if (!scm) {
        return os_error("cannot open the service manager");
    }
    // COM and the network must be up first.
    const wchar_t dependencies[] = L"RpcSs\0Tcpip\0";
    ScHandle s(CreateServiceW(scm.get(), name.c_str(), display.c_str(), SERVICE_ALL_ACCESS,
                              SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                              command.c_str(), nullptr, nullptr, dependencies,
                              account.empty() ? nullptr : account.c_str(),
                              account.empty() || password.empty() ? nullptr : password.c_str()));
    if (!s) {
        return os_error("cannot create the service " + to_utf8(name));
    }
    wchar_t description[] =
        L"Carries OPC Classic traffic between computers over one encrypted TCP connection.";
    SERVICE_DESCRIPTIONW d = {description};
    ChangeServiceConfig2W(s.get(), SERVICE_CONFIG_DESCRIPTION, &d);

    // Recovery actions (REL-009).
    SC_ACTION actions[3];
    for (int i = 0; i < 3; ++i) {
        actions[i].Type = SC_ACTION_RESTART;
        actions[i].Delay = kRestartDelaysMs[i];
    }
    SERVICE_FAILURE_ACTIONSW fa = {};
    fa.dwResetPeriod = kFailureResetSeconds;
    fa.cActions = 3;
    fa.lpsaActions = actions;
    if (!ChangeServiceConfig2W(s.get(), SERVICE_CONFIG_FAILURE_ACTIONS, &fa)) {
        const Error e = os_error("cannot set the recovery actions");
        DeleteService(s.get());
        return e;
    }
    // Also when the service stops with an error code rather than crashing
    // (Vista and later; refused harmlessly where not supported).
    SERVICE_FAILURE_ACTIONS_FLAG flag = {TRUE};
    ChangeServiceConfig2W(s.get(), SERVICE_CONFIG_FAILURE_ACTIONS_FLAG, &flag);
    return Error::success();
}

Error uninstall_service(const std::wstring& name) {
    ScHandle scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!scm) {
        return os_error("cannot open the service manager");
    }
    ScHandle s(OpenServiceW(scm.get(), name.c_str(), DELETE | SERVICE_STOP | SERVICE_QUERY_STATUS));
    if (!s) {
        return os_error("cannot open the service " + to_utf8(name));
    }
    SERVICE_STATUS st = {};
    if (ControlService(s.get(), SERVICE_CONTROL_STOP, &st)) {
        for (int i = 0; i < 300 && st.dwCurrentState != SERVICE_STOPPED; ++i) {
            Sleep(100);
            if (!QueryServiceStatus(s.get(), &st)) {
                break;
            }
        }
    }
    if (!DeleteService(s.get())) {
        return os_error("cannot remove the service " + to_utf8(name));
    }
    return Error::success();
}

// ------------------------------------------------------------ service entry

namespace {

class Session : public ServiceSession {
public:
    Session() : stop_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~Session() override { CloseHandle(stop_); }

    bool attach(const std::wstring& name) {
        handle_ = RegisterServiceCtrlHandlerExW(name.c_str(), &Session::control, this);
        return handle_ != nullptr;
    }
    void report(DWORD state, DWORD exit_code, DWORD wait_hint) {
        SERVICE_STATUS st = {};
        st.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
        st.dwCurrentState = state;
        st.dwControlsAccepted =
            state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
        if (exit_code != 0) {
            st.dwWin32ExitCode = ERROR_SERVICE_SPECIFIC_ERROR;
            st.dwServiceSpecificExitCode = exit_code;
        }
        st.dwCheckPoint = state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING
                              ? ++checkpoint_
                              : 0;
        st.dwWaitHint = wait_hint;
        SetServiceStatus(handle_, &st);
    }
    void running() override { report(SERVICE_RUNNING, 0, 0); }
    void wait_for_stop() override {
        WaitForSingleObject(stop_, INFINITE);
        report(SERVICE_STOP_PENDING, 0, 30000);
    }

private:
    static DWORD WINAPI control(DWORD code, DWORD, LPVOID, LPVOID context) {
        Session* self = static_cast<Session*>(context);
        if (code == SERVICE_CONTROL_STOP || code == SERVICE_CONTROL_SHUTDOWN) {
            SetEvent(self->stop_);
            return NO_ERROR;
        }
        if (code == SERVICE_CONTROL_INTERROGATE) {
            return NO_ERROR;
        }
        return ERROR_CALL_NOT_IMPLEMENTED;
    }

    HANDLE stop_;
    SERVICE_STATUS_HANDLE handle_ = nullptr;
    DWORD checkpoint_ = 0;
};

std::wstring g_name;
ServiceBody g_body = nullptr;
int g_result = 0;

void WINAPI service_main(DWORD, LPWSTR*) {
    Session session;
    if (!session.attach(g_name)) {
        g_result = 1;
        return;
    }
    session.report(SERVICE_START_PENDING, 0, 30000);
    g_result = g_body(session);
    session.report(SERVICE_STOPPED, static_cast<DWORD>(g_result), 0);
}

}  // namespace

int run_as_service(const std::wstring& name, ServiceBody body) {
    g_name = name;
    g_body = body;
    std::vector<wchar_t> n(name.begin(), name.end());
    n.push_back(L'\0');
    SERVICE_TABLE_ENTRYW table[] = {{n.data(), &service_main}, {nullptr, nullptr}};
    if (!StartServiceCtrlDispatcherW(table)) {
        if (GetLastError() == ERROR_FAILED_SERVICE_CONTROLLER_CONNECT) {
            std::printf("this command is used by Windows to start the service; to run the "
                        "tunneler in this window, use \"spancom console\"\n");
        } else {
            std::printf("cannot connect to the service manager (Windows error %lu)\n",
                        GetLastError());
        }
        return 1;
    }
    return g_result;
}

}  // namespace service
}  // namespace spancom
