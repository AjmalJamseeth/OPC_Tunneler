// Windows service control (M-01, WP-2.11; TUN-002, REL-009): install with
// recovery actions, uninstall, and the entry used when Windows starts the
// service.
#pragma once

#include <string>

#include "core/error.h"

namespace spancom {
namespace service {

const wchar_t* const kServiceName = L"SpanComTunneler";
const wchar_t* const kDisplayName = L"SpanCOM OPC Tunneler";

// Recovery actions set at install (REL-009): restart after these delays;
// the failure count is reset after kFailureResetSeconds without a failure.
const unsigned kRestartDelaysMs[3] = {5000, 30000, 60000};
const unsigned kFailureResetSeconds = 24 * 3600;

// Installs this program as an automatic-start service. data: the data root
// (empty for the default). account empty: LocalSystem (provisional default,
// WP-2.11 brief); otherwise the account is granted "log on as a service".
// Needs administrator rights.
// program: the executable to register; empty for this one.
Error install_service(const std::wstring& name, const std::wstring& data,
                      const std::wstring& account, const std::wstring& password,
                      const std::wstring& program = std::wstring());

// Stops the service if it runs, then removes it. Needs administrator rights.
Error uninstall_service(const std::wstring& name);

// The state of an installed service (WP-4.1, `spancom service status`).
enum class ServiceState { not_installed, stopped, starting, running, stopping, other };
const char* service_state_name(ServiceState state);  // "not installed", "stopped", ...

// The state; not_installed when there is no such service. An error only when
// the service manager cannot be asked.
Result<ServiceState> query_service(const std::wstring& name);

// Starts or stops the service and waits up to wait_ms for it to be running
// or stopped. Usually needs administrator rights.
Error start_service(const std::wstring& name, unsigned wait_ms);
Error stop_service(const std::wstring& name, unsigned wait_ms);

// What the service body sees while Windows runs it.
class ServiceSession {
public:
    virtual ~ServiceSession() {}
    // Start-up finished: tells Windows the service is running.
    virtual void running() = 0;
    // Returns when Windows asks the service to stop (stop or shutdown).
    virtual void wait_for_stop() = 0;
};

// The service body: started, runs until stopped, returns 0 or a failure
// code (reported to Windows as a service-specific error).
typedef int (*ServiceBody)(ServiceSession& session);

// Connects to the Service Control Manager and runs body as the service
// name. Returns when the service has stopped. Run from a console instead,
// it fails with a message saying to use "spancom console".
int run_as_service(const std::wstring& name, ServiceBody body);

}  // namespace service
}  // namespace spancom
