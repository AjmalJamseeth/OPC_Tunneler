// Service host (M-01, WP-2.11): starts the node's parts in order, supervises
// them, and stops them in reverse order. The same host runs as a Windows
// service and in a console window (TUN-002).
//
// Start-up order:
//   folders (data root, identity\, data\, data\dumps\) -> configuration ->
//   node identity (loaded, or created at first start) -> peer and enrolment
//   stores -> I/O pool and timer thread -> one link with its channel layer
//   per configured link -> supervisor (status file, watchdog).
//
// While running, the supervisor reloads config.json when it changes and
// applies exposures and the logging level at once; other changes wait for a
// restart and are named in the status (CFG-007, WP-4.4, ADR-0036).
//
// The licence (WP-5.1, ADR-0044) is checked at the start and whenever
// licence.lic changes. Links no licence covers run for the trial session from
// the start; then they are stopped with the reason, and the host runs on.
//
// The program must hold a security::CryptoScope for as long as a host runs.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/config.h"
#include "core/error.h"

namespace spancom {
namespace service {

struct HostOptions {
    // Empty: the default data root (%ProgramData%\SpanCOM OPC Tunneler).
    std::wstring data_root;
    unsigned io_threads = 4;
    std::uint32_t status_interval_ms = 1000;
    // The supervisor declares a worker hung when the I/O pool or the timer
    // thread has not answered a heartbeat for this long (REL-009).
    std::uint32_t watchdog_ms = 30000;
    // The process-wide crash handlers (dumps). Tests keep their own.
    bool install_crash_handler = true;
    // Service mode: machine-wide registration naming the service; console
    // mode: registration for the current user, removed at stop.
    bool service_mode = false;
    std::wstring service_name;
    // The trial session (LIC-002, WP-5.1, ADR-0044 point 6): how long links
    // that no licence covers run from the start. Never longer than 2 hours.
    std::uint64_t trial_ms = 2ull * 3600ull * 1000ull;
    // Tests only: called instead of writing a dump and ending the process
    // when the watchdog fires.
    std::function<void(const std::string& what)> on_watchdog;
};

// Removes the OPC server registrations a host recorded in
// root\data\registered.txt (WP-5.2): with machine true those for the whole
// computer (service mode; administrator), otherwise the current user's.
// The file is emptied. Used by "spancom service remove".
Error remove_recorded_registrations(const std::wstring& root, bool machine);

class Host {
public:
    explicit Host(HostOptions options);
    ~Host();  // stop()
    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;

    // Starts everything. An error means nothing is left running. Problems
    // with single links do not fail the start; they show in the status.
    Error start();
    // Stops in reverse order. Safe to call more than once.
    void stop();

    const std::wstring& data_root() const { return root_; }
    std::wstring config_path() const { return root_ + L"\\config.json"; }
    std::wstring identity_folder() const { return root_ + L"\\identity"; }
    std::wstring status_path() const { return root_ + L"\\data\\status.json"; }
    std::wstring dumps_folder() const { return root_ + L"\\data\\dumps"; }
    std::wstring licence_path() const { return root_ + L"\\licence.lic"; }  // WP-5.1

    // %ProgramData%\SpanCOM OPC Tunneler (the all-users application-data
    // folder on systems without %ProgramData%).
    static std::wstring default_data_root();

    // Tests only: runs fn on the I/O pool (to stall it).
    void post_for_tests(std::function<void()> fn);

private:
    struct Parts;
    void supervise();
    void check_config();  // WP-4.4: reloads config.json when it changed
    void check_licence();  // WP-5.1: licence.lic, the trial clock, links it ends
    void log_licence(Parts& p, const char* when);
    void write_status();
    void check_watchdog();
    Error start_facades(Parts& p);
    void stop_facades(Parts& p);
    void record_registrations(Parts& p);
    void remove_stale_registrations(Parts& p, int scope);

    HostOptions options_;
    std::wstring root_;
    std::unique_ptr<Parts> parts_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool stopping_ = false;
    bool watchdog_fired_ = false;
    std::atomic<std::uint64_t> io_beat_ms_;
    std::atomic<std::uint64_t> timer_beat_ms_;
    std::thread supervisor_;
};

}  // namespace service
}  // namespace spancom
