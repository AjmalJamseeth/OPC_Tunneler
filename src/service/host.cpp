#include "service/host.h"

#include <windows.h>
#include <sddl.h>
#include <shlobj.h>

#include <chrono>

#include "core/config_store.h"
#include "core/json.h"
#include "core/text.h"
#include "core/version.h"
#include "link/link.h"
#include "link/mux.h"
#include "link/timer.h"
#include "security/identity.h"
#include "security/pairing.h"
#include "security/secret_store.h"
#include "service/crash.h"
#include "transport/io_service.h"

namespace spancom {
namespace service {

namespace {

std::uint64_t now_ms() { return link::TimerService::now_ms(); }

bool exists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

Error make_folder(const std::wstring& path, const std::wstring& sddl) {
    if (exists(path)) {
        return Error::success();
    }
    SECURITY_ATTRIBUTES sa = {};
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!sddl.empty()) {
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1,
                                                                  &sd, nullptr)) {
            return Error(ErrorCode::internal, "cannot build the access list for " + to_utf8(path),
                         GetLastError());
        }
        sa.nLength = sizeof sa;
        sa.lpSecurityDescriptor = sd;
    }
    const BOOL ok = CreateDirectoryW(path.c_str(), sddl.empty() ? nullptr : &sa);
    const DWORD err = GetLastError();
    if (sd != nullptr) {
        LocalFree(sd);
    }
    if (!ok && err != ERROR_ALREADY_EXISTS) {
        return Error(ErrorCode::access_denied, "cannot create the folder " + to_utf8(path), err);
    }
    return Error::success();
}

json::Value str(const std::string& s) { return json::Value::make_string(s); }

}  // namespace

// Everything the host owns, created in start() and destroyed in stop().
struct Host::Parts {
    std::unique_ptr<transport::WinsockScope> winsock;
    std::unique_ptr<config::Store> store;
    config::Config config;
    std::shared_ptr<security::NodeIdentity> identity;
    std::unique_ptr<security::PeerStore> peers;
    std::unique_ptr<security::EnrolmentStore> enrolments;
    std::shared_ptr<security::NodeAuthority> authority;
    std::unique_ptr<transport::IoService> io;
    std::unique_ptr<link::TimerService> timers;
    struct LinkPart {
        std::string name;
        config::LinkMode mode = config::LinkMode::listen;
        std::shared_ptr<link::Mux> mux;
        std::shared_ptr<link::Link> link;
        std::string start_error;
    };
    std::vector<LinkPart> links;
    std::vector<std::string> notes;  // start-up problems that did not stop the host
    std::uint64_t started_utc = 0;
};

Host::Host(HostOptions options)
    : options_(std::move(options)),
      root_(options_.data_root.empty() ? default_data_root() : options_.data_root),
      io_beat_ms_(0),
      timer_beat_ms_(0) {}

Host::~Host() { stop(); }

std::wstring Host::default_data_root() {
    wchar_t buf[MAX_PATH] = {};
    if (SHGetFolderPathW(nullptr, CSIDL_COMMON_APPDATA, nullptr, SHGFP_TYPE_CURRENT, buf) != S_OK) {
        return L"C:\\ProgramData\\SpanCOM OPC Tunneler";
    }
    return std::wstring(buf) + L"\\SpanCOM OPC Tunneler";
}

Error Host::start() {
    if (parts_) {
        return Error(ErrorCode::invalid_argument, "the host has already been started");
    }
    std::unique_ptr<Parts> p(new Parts);
    p->started_utc = current_time_utc();

    // 1. Folders. The dump folder gets the key file's access list: a dump of
    // this process contains the private key (review note R-15). The account
    // the host runs under needs to write there too.
    Result<std::string> sid = security::current_account_sid();
    if (!sid.ok()) {
        return sid.error();
    }
    const std::wstring dump_sddl = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;" +
                                   from_utf8(sid.value()) + L")";
    Error e = make_folder(root_, std::wstring());
    if (e.ok()) e = make_folder(identity_folder(), std::wstring());
    if (e.ok()) e = make_folder(root_ + L"\\data", std::wstring());
    if (e.ok()) e = make_folder(dumps_folder(), dump_sddl);
    if (!e.ok()) {
        return e;
    }
    if (options_.install_crash_handler) {
        crash::install(dumps_folder());
    }

    // 2. Configuration (M-02).
    p->store.reset(new config::Store(config_path()));
    const config::LoadReport report = p->store->load();
    if (!p->store->has_active()) {
        return Error(ErrorCode::not_found,
                     "no usable configuration: " + (report.error.ok()
                                                        ? to_utf8(config_path()) + " is missing"
                                                        : report.error.to_string()));
    }
    if (report.used_backup) {
        p->notes.push_back("config.json was refused, the backup is in use: " +
                           report.error.to_string());
    }
    p->config = p->store->active();

    // 3. Identity: loaded, or created at the first start. (The program holds
    // the crypto library's scope for its whole life; it is not nestable.)
    if (exists(identity_folder() + L"\\node.crt") || exists(identity_folder() + L"\\node.key")) {
        Result<std::shared_ptr<security::NodeIdentity>> id =
            security::NodeIdentity::load(identity_folder());
        if (!id.ok()) {
            return Error(id.error().code(), "the node identity cannot be loaded (it is not "
                                            "replaced automatically): " +
                                                id.error().to_string());
        }
        p->identity = id.take();
    } else {
        Result<std::shared_ptr<security::NodeIdentity>> id =
            security::NodeIdentity::create(p->config.node_name);
        if (!id.ok()) {
            return id.error();
        }
        p->identity = id.take();
        e = p->identity->save(identity_folder(), sid.value());
        if (!e.ok()) {
            return e;
        }
    }

    // 4. Authorised peers and enrolments (WP-1.6). A damaged list accepts
    // nobody; the host still starts and says so.
    p->peers.reset(new security::PeerStore(identity_folder() + L"\\peers.dat", sid.value()));
    p->enrolments.reset(
        new security::EnrolmentStore(identity_folder() + L"\\enrolments.dat", sid.value()));
    if (exists(identity_folder() + L"\\peers.dat")) {
        e = p->peers->load();
        if (!e.ok()) p->notes.push_back("authorised-peer list: " + e.to_string());
    }
    if (exists(identity_folder() + L"\\enrolments.dat")) {
        e = p->enrolments->load();
        if (!e.ok()) p->notes.push_back("enrolment list: " + e.to_string());
    }
    p->authority = std::make_shared<security::NodeAuthority>(
        *p->peers, *p->enrolments,
        [](const std::string&, const std::string&, const std::string&) {});  // audit: WP-3.2

    // 5. Threads.
    p->winsock.reset(new transport::WinsockScope);
    if (!p->winsock->ok()) {
        return Error(ErrorCode::internal, "Windows sockets cannot be started");
    }
    p->io.reset(new transport::IoService);
    e = p->io->start(options_.io_threads);
    if (!e.ok()) {
        return e;
    }
    p->timers.reset(new link::TimerService);
    p->timers->start();

    // 6. Links, each with its channel layer.
    for (const config::Link& cl : p->config.links) {
        Parts::LinkPart lp;
        lp.name = cl.name;
        lp.mode = cl.mode;
        link::LinkSettings ls = link::settings_from_config(cl, p->config.node_name,
                                                           version::full());
        ls.authority = p->authority;
        link::Mux::Settings ms;
        ms.call_timeout_ms = cl.call_timeout_ms;  // from the configuration (review R-16)
        lp.mux = link::Mux::create(*p->timers, ms, link::Mux::Handlers());
        lp.link = link::Link::create(*p->io, *p->timers, p->identity, ls,
                                     lp.mux->link_handlers());
        lp.mux->attach(lp.link, cl.mode == config::LinkMode::dial);
        const Error le = lp.link->start();
        if (!le.ok()) {
            lp.start_error = le.to_string();
        }
        p->links.push_back(std::move(lp));
    }

    // 7. Supervisor.
    parts_ = std::move(p);
    io_beat_ms_ = now_ms();
    timer_beat_ms_ = now_ms();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = false;
        watchdog_fired_ = false;
    }
    supervisor_ = std::thread([this] { supervise(); });
    return Error::success();
}

void Host::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    cv_.notify_all();
    if (supervisor_.joinable()) {
        supervisor_.join();
    }
    if (!parts_) {
        return;
    }
    // Reverse order: links, then threads, then stores.
    for (Parts::LinkPart& lp : parts_->links) {
        lp.link->stop();
        lp.mux->detach();
    }
    parts_->timers->stop();
    parts_->io->stop();
    write_status();  // the last one says "stopped"
    parts_->links.clear();
    parts_.reset();
}

void Host::post_for_tests(std::function<void()> fn) {
    if (parts_) {
        parts_->io->post(std::move(fn));
    }
}

void Host::supervise() {
    for (;;) {
        // Heartbeats through both kinds of worker (REL-009).
        parts_->io->post([this] { io_beat_ms_ = now_ms(); });
        parts_->timers->schedule(0, [this] { timer_beat_ms_ = now_ms(); });
        write_status();
        check_watchdog();
        std::unique_lock<std::mutex> lock(mutex_);
        if (cv_.wait_for(lock, std::chrono::milliseconds(options_.status_interval_ms),
                         [this] { return stopping_; })) {
            return;
        }
    }
}

void Host::check_watchdog() {
    const std::uint64_t now = now_ms();
    std::string what;
    if (now - io_beat_ms_.load() > options_.watchdog_ms) {
        what = "the network worker pool has not answered for " +
               std::to_string(now - io_beat_ms_.load()) + " ms";
    } else if (now - timer_beat_ms_.load() > options_.watchdog_ms) {
        what = "the timer thread has not answered for " +
               std::to_string(now - timer_beat_ms_.load()) + " ms";
    }
    if (what.empty()) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (watchdog_fired_) {
            return;
        }
        watchdog_fired_ = true;
    }
    if (options_.on_watchdog) {
        options_.on_watchdog(what);
        return;
    }
    // A hung worker cannot be repaired from here: record it, write a dump of
    // the hung process and end with a failure code, so that the Windows
    // recovery actions restart the service.
    crash::write_dump(dumps_folder(), "watchdog");
    ExitProcess(crash::kExitWatchdog);
}

void Host::write_status() {
    if (!parts_) {
        return;
    }
    bool stopping = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping = stopping_;
    }
    json::Value doc = json::Value::make_object();
    doc.set("node", str(parts_->config.node_name));
    doc.set("role", str(config::role_name(parts_->config.role)));
    doc.set("state", str(stopping ? "stopped" : "running"));
    doc.set("pid", json::Value::make_integer(static_cast<std::int64_t>(GetCurrentProcessId())));
    doc.set("build", str(version::full()));
    doc.set("fingerprint", str(parts_->identity ? parts_->identity->fingerprint() : ""));
    doc.set("started_utc", json::Value::make_integer(static_cast<std::int64_t>(
                               parts_->started_utc)));
    doc.set("written_utc",
            json::Value::make_integer(static_cast<std::int64_t>(current_time_utc())));
    json::Value links = json::Value::make_array();
    for (const Parts::LinkPart& lp : parts_->links) {
        const link::LinkStatus st = lp.link->status();
        json::Value l = json::Value::make_object();
        l.set("name", str(lp.name));
        l.set("mode", str(config::link_mode_name(lp.mode)));
        l.set("state", str(link::link_state_name(st.state)));
        l.set("port", json::Value::make_integer(lp.link->listen_port()));
        l.set("peer_node", str(st.peer_node_id));
        l.set("peer_fingerprint", str(st.peer_fingerprint));
        l.set("last_error", str(lp.start_error.empty() ? st.last_error : lp.start_error));
        links.push_back(std::move(l));
    }
    doc.set("links", std::move(links));
    json::Value notes = json::Value::make_array();
    for (const std::string& n : parts_->notes) {
        notes.push_back(str(n));
    }
    doc.set("notes", std::move(notes));
    // Facade (M-06) and connector (M-07) follow in WP-2.1 and WP-2.2.
    config::write_file_atomic(status_path(), json::write(doc), std::wstring());
}

}  // namespace service
}  // namespace spancom
