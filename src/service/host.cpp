#include "service/host.h"

#include <windows.h>
#include <sddl.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <map>

#include "connector/connector.h"
#include "core/config_diff.h"
#include "core/config_store.h"
#include "core/json.h"
#include "core/log.h"
#include "core/text.h"
#include "core/version.h"
#include "facade/facade.h"
#include "facade/registration.h"
#include "licence/licence.h"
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

// An audit record of a link or pairing event, written off the calling
// thread: those events come from the shared network threads, which must not
// wait for the disk (ADR-0016). Such events are rare.
void append_soon(const std::shared_ptr<security::AuditLog>& audit, std::string line) {
    std::thread([audit, line] { audit->append({line}); }).detach();
}

}  // namespace

namespace {

std::uint64_t now_ms() { return link::TimerService::now_ms(); }

// What tells a changed config.json apart (WP-4.4): its size and last write.
std::uint64_t file_stamp(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA a = {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) return 0;
    const std::uint64_t t =
        (static_cast<std::uint64_t>(a.ftLastWriteTime.dwHighDateTime) << 32) | a.ftLastWriteTime.dwLowDateTime;
    const std::uint64_t size = (static_cast<std::uint64_t>(a.nFileSizeHigh) << 32) | a.nFileSizeLow;
    return t ^ (size * 0x9E3779B97F4A7C15ull) ^ 1u;  // never 0 for an existing file
}

// The shutdown reason a client sees when its exposure changed (ADR-0036).
const wchar_t* const kConfigChangedReason = L"The tunnel's configuration for this server changed";

// The exposures of one link, replaced as a whole when the configuration
// changes while running (WP-4.4). The lookup reads it for every OPEN.
struct ExposureTable {
    struct Entry {
        config::Exposure exposure;
        std::shared_ptr<const security::ItemRules> rules;  // made once (SEC-007, WP-3.1)
    };
    std::mutex mutex;
    std::vector<Entry> entries;

    void set(const std::vector<config::Exposure>& all, const std::string& link) {
        std::vector<Entry> next;
        for (const config::Exposure& x : all) {
            if (x.link != link) continue;
            Entry e;
            e.exposure = x;
            if (x.has_rules) {
                e.rules = std::make_shared<const security::ItemRules>(
                    security::ItemRules::from_lists(x.rules.browse, x.rules.read, x.rules.write));
            }
            next.push_back(e);
        }
        std::lock_guard<std::mutex> lock(mutex);
        entries.swap(next);
    }
    // The trace switch of the exposure (DGN-003, WP-4.6), as configured now.
    bool traced(const std::wstring& name) {
        std::lock_guard<std::mutex> lock(mutex);
        for (const Entry& en : entries) {
            if (from_utf8(en.exposure.server) == name) return en.exposure.trace;
        }
        return false;
    }
    bool find(const std::wstring& name, connector::Exposure* out) {
        std::lock_guard<std::mutex> lock(mutex);
        // Only what is listed for this link is exposed (SEC-005).
        for (const Entry& en : entries) {
            const config::Exposure& e = en.exposure;
            if (from_utf8(e.server) == name) {
                out->prog_id = name;
                out->read_only = e.read_only;
                out->rules = en.rules;
                // Store-and-forward (REL-006, WP-3.3): off by default.
                out->buffer_bytes =
                    e.buffer.enabled ? static_cast<std::uint64_t>(e.buffer.max_mb) * 1024u * 1024u : 0;
                return true;
            }
        }
        return false;
    }
};

// What other threads read of the licence (WP-5.1): the connector for every
// OPEN (the DA flag), the status items for their link. The supervisor writes.
struct LicenceView {
    std::mutex mutex;
    std::uint32_t features = licence::kAllFeatures;
    std::map<std::string, std::string> link_text;

    bool allows(const char* feature) {
        const std::uint32_t flag = licence::parse_features(feature, nullptr);
        std::lock_guard<std::mutex> lock(mutex);
        return flag != 0 && (features & flag) == flag;
    }
    void set_features(std::uint32_t f) {
        std::lock_guard<std::mutex> lock(mutex);
        features = f;
    }
    void set_text(const std::string& link, const std::string& text) {
        std::lock_guard<std::mutex> lock(mutex);
        link_text[link] = text;
    }
    std::string text(const std::string& link) {
        std::lock_guard<std::mutex> lock(mutex);
        const auto it = link_text.find(link);
        return it == link_text.end() ? std::string("not checked") : it->second;
    }
};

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

// The node's authority, which also drops an imported pairing token once the
// exporter has accepted it (WP-4.1, ADR-0033 point 6).
class HostAuthority : public security::NodeAuthority {
public:
    HostAuthority(security::PeerStore& peers, security::EnrolmentStore& enrolments,
                  RefusedHandler on_refused, security::PendingStore& pending)
        : NodeAuthority(peers, enrolments, std::move(on_refused)), pending_(pending) {}

    Error enrolled_with(const std::string& link, const std::string& fingerprint,
                        const std::string& peer_name) override {
        const Error e = NodeAuthority::enrolled_with(link, fingerprint, peer_name);
        if (e.ok()) {
            // A failure here leaves a token that the exporter would refuse as
            // used; it is not sent again, because the peer is now known.
            pending_.remove(link);
        }
        return e;
    }

private:
    security::PendingStore& pending_;
};

}  // namespace

// Everything the host owns, created in start() and destroyed in stop().
struct Host::Parts {
    std::unique_ptr<transport::WinsockScope> winsock;
    std::unique_ptr<config::Store> store;
    config::Config config;
    std::shared_ptr<security::NodeIdentity> identity;
    std::unique_ptr<security::PeerStore> peers;
    std::unique_ptr<security::EnrolmentStore> enrolments;
    std::unique_ptr<security::PendingStore> pending;  // imported tokens (WP-4.1)
    std::shared_ptr<security::NodeAuthority> authority;
    std::shared_ptr<security::AuditLog> audit;  // SEC-008, WP-3.2
    std::unique_ptr<transport::IoService> io;
    std::unique_ptr<link::TimerService> timers;
    struct LinkPart {
        std::string name;
        config::LinkMode mode = config::LinkMode::listen;
        std::shared_ptr<link::Mux> mux;
        std::shared_ptr<link::Link> link;
        std::shared_ptr<connector::Connector> connector;  // server-side role
        std::shared_ptr<facade::Facade> facade;           // client-side role
        std::shared_ptr<ExposureTable> exposures;         // server-side role (WP-4.4)
        std::string start_error;
        // WP-5.1: the pinned peer, what the licence says of this link, and
        // whether the end of the trial stopped it.
        std::string peer_fingerprint;
        std::string licence_text;
        bool trial_stopped = false;
    };
    HRESULT com_init = E_FAIL;
    std::vector<DWORD> class_cookies;  // class objects registered with COM
    struct Registered {
        GUID clsid;
        std::wstring prog_id;
    };
    std::vector<Registered> registered;
    std::vector<LinkPart> links;
    std::vector<std::string> notes;  // start-up problems that did not stop the host
    std::uint64_t started_utc = 0;
    // WP-4.4: the configuration file as last read, why a changed file was
    // refused (empty: it was not), and what waits for a restart.
    std::uint64_t config_stamp = 0;
    std::string config_error;
    std::vector<std::string> restart_needed;
    // WP-5.1 (LIC-001..003, ADR-0044): the licence as checked at the start
    // and whenever licence.lic changes, the trial clock of this run, and what
    // other threads read of it.
    licence::NodeLicence licence;
    std::uint64_t licence_stamp = 0;
    std::unique_ptr<licence::Trial> trial;
    std::shared_ptr<LicenceView> licence_view = std::make_shared<LicenceView>();
    // WP-4.6 (DGN-002, DGN-003, ADR-0038): the service log (file, and the
    // event log in service mode) and the protocol trace, each written by
    // its own writer thread. Declared last: destroyed first, after the
    // final records.
    std::shared_ptr<Logger> log = std::make_shared<Logger>();
    std::shared_ptr<Logger> trace = std::make_shared<Logger>();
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
    if (e.ok()) e = make_folder(root_ + L"\\data\\buffer", std::wstring());  // WP-3.3
    if (e.ok()) e = make_folder(dumps_folder(), dump_sddl);
    if (e.ok()) e = make_folder(root_ + L"\\data\\logs", std::wstring());  // WP-4.6
    if (!e.ok()) {
        return e;
    }
    {
        // The service log: 10 MiB, 5 old files (ADR-0038); one writer thread.
        auto file = std::make_shared<FileLogSink>(root_ + L"\\data\\logs\\spancom.log", 10ull << 20, 5);
        if (file->open().ok()) p->log->add_sink(std::make_shared<AsyncLogSink>(file));
        if (options_.service_mode) {
            p->log->add_sink(std::make_shared<AsyncLogSink>(std::make_shared<EventLogSink>(L"SpanCOM OPC Tunneler")));
        }
        auto trace_file = std::make_shared<FileLogSink>(root_ + L"\\data\\logs\\trace.log", 10ull << 20, 2);
        if (trace_file->open().ok()) p->trace->add_sink(std::make_shared<AsyncLogSink>(trace_file));
        p->trace->set_level(LogLevel::info);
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
    p->config_stamp = file_stamp(config_path());
    p->log->set_level(p->config.log_level);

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
    // The audit log (SEC-008, WP-3.2): data\audit.log, append-only.
    p->audit = std::make_shared<security::AuditLog>(root_ + L"\\data\\audit.log");
    std::shared_ptr<security::AuditLog> audit = p->audit;
    // Tokens from imported pairing files (WP-4.1): sent once by their link.
    p->pending.reset(
        new security::PendingStore(identity_folder() + L"\\pending.dat", sid.value()));
    if (exists(identity_folder() + L"\\pending.dat")) {
        e = p->pending->load();
        if (!e.ok()) p->notes.push_back("waiting pairing tokens: " + e.to_string());
    }
    p->authority = std::make_shared<HostAuthority>(
        *p->peers, *p->enrolments,
        [audit](const std::string& link, const std::string& fingerprint, const std::string& reason) {
            append_soon(audit, security::AuditLog::line(
                                   "refused", {{"link", link}, {"fingerprint", fingerprint}, {"reason", reason}}));
        },
        *p->pending);

    // 4b. The licence (WP-5.1, ADR-0044). The trial clock starts now.
    p->trial.reset(new licence::Trial(now_ms(), std::min<std::uint64_t>(options_.trial_ms, licence::kTrialMs)));
    p->licence_stamp = file_stamp(licence_path());
    p->licence = licence::check_node(licence_path(), p->identity->fingerprint(), licence::today_utc(),
                                     licence::product_public_key());
    p->licence_view->set_features(licence::features_in_force(p->licence, false));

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
        // An imported pairing token waits for this link's first connection;
        // once the exporter is a known peer it is never sent (WP-4.1).
        security::PendingEnrolment pe;
        if (cl.mode == config::LinkMode::dial && p->pending->find(cl.name, current_time_utc(), &pe) &&
            !p->peers->contains(cl.name, pe.fingerprint)) {
            ls.enrol_token = pe.token;
        }
        link::Mux::Settings ms;
        ms.call_timeout_ms = cl.call_timeout_ms;  // from the configuration (review R-16)
        const bool dialing = cl.mode == config::LinkMode::dial;
        const config::Role role = p->config.role;
        // Server side (TUN-001): a connector serving this link's exposures.
        auto conn_holder = std::make_shared<std::weak_ptr<connector::Connector>>();
        // Client side: a facade for this link's remotes.
        if (role != config::Role::server_side) {
            lp.facade = facade::Facade::create(cl.call_timeout_ms);
        }
        // One link can carry both: channels this node opened are facade
        // sessions, channels the peer opened are connector sessions. M-06 and
        // M-07 never call each other.
        link::Mux::Handlers fh = lp.facade ? lp.facade->mux_handlers() : link::Mux::Handlers();
        link::Mux::Handlers h;
        auto ours = [dialing](std::uint32_t ch) { return ((ch % 2) == 1) == dialing; };
        h.on_request = [conn_holder](std::uint32_t ch, std::uint16_t t, std::uint32_t id,
                                     const std::string& b) {
            if (auto c = conn_holder->lock()) c->on_request(ch, t, id, b);
        };
        h.on_message = [conn_holder, fh, ours](std::uint32_t ch, std::uint16_t t,
                                               const std::string& b) {
            if (ours(ch)) {
                if (fh.on_message) fh.on_message(ch, t, b);
            } else if (auto c = conn_holder->lock()) {
                c->on_message(ch, t, b);
            }
        };
        std::shared_ptr<security::AuditLog> audit_log = p->audit;
        const std::string link_name = cl.name;
        std::shared_ptr<Logger> service_log = p->log;
        h.on_link = [conn_holder, fh, audit_log, link_name, service_log](bool up) {
            append_soon(audit_log,
                        security::AuditLog::line("link", {{"link", link_name}, {"state", up ? "up" : "down"}}));
            service_log->info("link", link_name + (up ? ": up" : ": down"));  // queued, never waits (WP-4.6)
            if (fh.on_link) fh.on_link(up);
            if (auto c = conn_holder->lock()) c->on_link(up);
        };
        lp.mux = link::Mux::create(*p->timers, ms, h);
        if (role != config::Role::client_side) {
            lp.exposures = std::make_shared<ExposureTable>();
            lp.exposures->set(p->config.exposures, cl.name);
            connector::ConnectorSettings cs;
            cs.call_timeout_ms = cl.call_timeout_ms;  // the hang guard (REL-005)
            cs.write_wait_ms = cl.call_timeout_ms / 3;  // review C-01, ADR-0025
            cs.audit = p->audit;                        // SEC-008, WP-3.2
            {
                // The protocol trace (DGN-003, WP-4.6): asked per message, so the
                // configuration's switch applies at once.
                std::shared_ptr<ExposureTable> traced = lp.exposures;
                std::shared_ptr<Logger> trace_log = p->trace;
                cs.trace_enabled = [traced](const std::wstring& x) { return traced->traced(x); };
                cs.trace = [trace_log](const std::string& line) { trace_log->info("trace", line); };
            }
            {
                // The licence flag, last of the checks (LIC-003, WP-5.1).
                std::shared_ptr<LicenceView> view = p->licence_view;
                cs.licensed = [view](const char* feature) { return view->allows(feature); };
            }
            cs.peer = from_utf8(cl.name);
            cs.buffer_dir = root_ + L"\\data\\buffer";  // WP-3.3
            std::shared_ptr<ExposureTable> table = lp.exposures;
            lp.connector = connector::Connector::create(
                std::make_shared<connector::MuxTransport>(lp.mux),
                [table](const std::wstring& name, connector::Exposure* out) { return table->find(name, out); },
                cs);
            *conn_holder = lp.connector;
        }
        if (lp.facade) lp.facade->attach(lp.mux);
        lp.link = link::Link::create(*p->io, *p->timers, p->identity, ls,
                                     lp.mux->link_handlers());
        if (lp.facade) {
            // What the status items show: this link and its channel layer (WP-4.5).
            std::weak_ptr<link::Link> wl = lp.link;
            std::weak_ptr<link::Mux> wm = lp.mux;
            std::shared_ptr<LicenceView> view = p->licence_view;  // LicenceState (WP-5.1)
            const std::string name = cl.name;
            lp.facade->set_status_source([wl, wm, view, name] {
                std::shared_ptr<link::Link> l = wl.lock();
                if (!l) return facade::StatusSnapshot();
                std::shared_ptr<link::Mux> m = wm.lock();
                facade::StatusSnapshot s =
                    facade::status_of(l->status(), m ? m->queued_total() : 0, link::TimerService::now_ms());
                s.licence_state = view->text(name);
                return s;
            });
        }
        lp.peer_fingerprint = cl.peer_fingerprint;
        lp.mux->attach(lp.link, cl.mode == config::LinkMode::dial);
        const Error le = lp.link->start();
        if (!le.ok()) {
            lp.start_error = le.to_string();
        }
        p->links.push_back(std::move(lp));
    }

    // 7. The facade's OPC servers (client side, TUN-004): registered with
    // Windows and offered to COM.
    if (p->config.role != config::Role::server_side) {
        e = start_facades(*p);
        if (!e.ok()) {
            p->notes.push_back("OPC server registration: " + e.to_string());
        }
    }

    for (const std::string& n : p->notes) p->log->warning("service", n);  // start-up problems
    for (const Parts::LinkPart& lp : p->links) {
        if (!lp.start_error.empty()) p->log->warning("link", lp.name + ": " + lp.start_error);
    }
    p->log->info("service", "started: node " + p->config.node_name + ", " + config::role_name(p->config.role) +
                                ", build " + version::full() + ", data folder " + to_utf8(root_));
    log_licence(*p, "at start");

    // 8. Supervisor.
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
    // Reverse order: COM class objects, links, then threads, then stores.
    stop_facades(*parts_);
    for (Parts::LinkPart& lp : parts_->links) {
        lp.link->stop();
        lp.mux->detach();
        if (lp.facade) lp.facade->detach();
        if (lp.connector) lp.connector->close_all();
    }
    parts_->timers->stop();
    parts_->io->stop();
    write_status();  // the last one says "stopped"
    parts_->log->info("service", "stopped");
    parts_->links.clear();
    parts_.reset();  // the log writers finish their lines
}

// Registers every configured remote as a local OPC server and offers its
// class object to COM. Console mode: for the current user, removed at stop.
// Service mode: for the machine (the service runs as an administrator
// account), kept after stop so that COM can start the service (TC-302);
// remotes no longer configured are removed at the next start (TC-301).
Error Host::start_facades(Parts& p) {
    p.com_init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(p.com_init)) {
        return Error(ErrorCode::internal, "COM cannot be started", static_cast<std::uint32_t>(p.com_init));
    }
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const facade::Scope scope =
        options_.service_mode ? facade::Scope::machine : facade::Scope::current_user;
    std::wstring command = L"\"" + std::wstring(exe) + L"\" " +
                           (options_.service_mode ? L"service" : L"console") + L" --data \"" +
                           root_ + L"\"";
    // Stale registrations from the last start.
    remove_stale_registrations(p, static_cast<int>(scope));
    Error first;
    for (const config::Remote& r : p.config.remotes) {
        Parts::LinkPart* lp = nullptr;
        for (Parts::LinkPart& l : p.links) {
            if (l.name == r.link) lp = &l;
        }
        if (lp == nullptr || !lp->facade) continue;
        if ((licence::features_in_force(p.licence, false) & licence::kDA) == 0) {
            // The licence does not include DA (LIC-003, WP-5.1).
            p.notes.push_back("the licence does not include DA: the remote server " + r.server + " is not offered");
            continue;
        }
        const std::wstring prog = from_utf8(r.local_progid.empty() ? r.server : r.local_progid);
        const GUID clsid = facade::class_id_for(p.config.node_name, prog);
        facade::ClassRegistration reg;
        reg.prog_id = prog;
        reg.description = L"SpanCOM tunnel to " + from_utf8(r.server) + L" (link " +
                          from_utf8(r.link) + L")";
        reg.local_server = command;
        reg.service_name = options_.service_mode ? options_.service_name : std::wstring();
        Error e = facade::register_class(scope, clsid, reg);
        if (e.ok()) {
            p.registered.push_back(Parts::Registered{clsid, prog});
            Microsoft::WRL::ComPtr<IClassFactory> factory;
            // The status items under the remote's branch (DGN-001, WP-4.5).
            HRESULT hr = lp->facade->create_factory(from_utf8(r.server), from_utf8(r.status_branch), &factory);
            DWORD cookie = 0;
            if (SUCCEEDED(hr)) {
                hr = CoRegisterClassObject(clsid, factory.Get(), CLSCTX_LOCAL_SERVER,
                                           REGCLS_MULTIPLEUSE, &cookie);
            }
            if (SUCCEEDED(hr)) {
                p.class_cookies.push_back(cookie);
            } else {
                e = Error(ErrorCode::internal, "the OPC server " + to_utf8(prog) +
                                                   " cannot be offered to COM",
                          static_cast<std::uint32_t>(hr));
            }
        }
        if (!e.ok() && first.ok()) first = e;
    }
    record_registrations(p);
    return first;
}

void Host::stop_facades(Parts& p) {
    for (DWORD cookie : p.class_cookies) CoRevokeClassObject(cookie);
    p.class_cookies.clear();
    if (!options_.service_mode) {
        for (const Parts::Registered& r : p.registered) {
            facade::unregister_class(facade::Scope::current_user, r.clsid, r.prog_id);
        }
        if (!p.registered.empty()) facade::remove_app_id(facade::Scope::current_user);
        p.registered.clear();
        record_registrations(p);
    }
    if (SUCCEEDED(p.com_init)) {
        CoUninitialize();
        p.com_init = E_FAIL;
    }
}

// The registrations made, in data\registered.txt: one "{clsid} ProgID" per
// line, so that a later start can remove those no longer configured.
void Host::record_registrations(Parts& p) {
    std::string text;
    for (const Parts::Registered& r : p.registered) {
        text += to_utf8(facade::guid_text(r.clsid)) + " " + to_utf8(r.prog_id) + "\n";
    }
    config::write_file_atomic(root_ + L"\\data\\registered.txt", text, std::wstring());
}

void Host::remove_stale_registrations(Parts& p, int scope_value) {
    const facade::Scope scope = static_cast<facade::Scope>(scope_value);
    Result<std::string> text = config::read_file(root_ + L"\\data\\registered.txt", 1u << 20);
    if (!text.ok()) return;
    std::size_t pos = 0;
    const std::string& t = text.value();
    while (pos < t.size()) {
        const std::size_t end = t.find('\n', pos);
        const std::string line = t.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        pos = end == std::string::npos ? t.size() : end + 1;
        const std::size_t space = line.find(' ');
        if (space == std::string::npos) continue;
        CLSID clsid;
        if (FAILED(CLSIDFromString(from_utf8(line.substr(0, space)).c_str(), &clsid))) continue;
        const std::wstring prog = from_utf8(line.substr(space + 1));
        bool still = false;
        for (const config::Remote& r : p.config.remotes) {
            const std::wstring want = from_utf8(r.local_progid.empty() ? r.server : r.local_progid);
            if (want == prog && facade::class_id_for(p.config.node_name, want) == clsid) still = true;
        }
        if (!still) facade::unregister_class(scope, clsid, prog);
    }
}

Error remove_recorded_registrations(const std::wstring& root, bool machine) {
    const std::wstring file = root + L"\\data\\registered.txt";
    if (!exists(file)) return Error::success();
    Result<std::string> text = config::read_file(file, 1u << 20);
    if (!text.ok()) return text.error();
    const facade::Scope scope = machine ? facade::Scope::machine : facade::Scope::current_user;
    Error first;
    bool any = false;
    std::size_t pos = 0;
    const std::string& t = text.value();
    while (pos < t.size()) {
        const std::size_t end = t.find('\n', pos);
        const std::string line = t.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        pos = end == std::string::npos ? t.size() : end + 1;
        const std::size_t space = line.find(' ');
        if (space == std::string::npos) continue;
        CLSID clsid;
        if (FAILED(CLSIDFromString(from_utf8(line.substr(0, space)).c_str(), &clsid))) continue;
        const Error e = facade::unregister_class(scope, clsid, from_utf8(line.substr(space + 1)));
        if (!e.ok() && first.ok()) first = e;
        any = true;
    }
    if (any) facade::remove_app_id(scope);
    if (first.ok()) first = config::write_file_atomic(file, std::string(), std::wstring());
    return first;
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
        check_config();
        check_licence();
        write_status();
        check_watchdog();
        std::unique_lock<std::mutex> lock(mutex_);
        if (cv_.wait_for(lock, std::chrono::milliseconds(options_.status_interval_ms),
                         [this] { return stopping_; })) {
            return;
        }
    }
}

// WP-4.4 (CFG-007, ADR-0036). Runs on the supervisor thread, which alone
// changes parts_->config after the start. No lock is held while sessions are
// ended (they send on the link).
void Host::check_config() {
    Parts& p = *parts_;
    const std::uint64_t stamp = file_stamp(config_path());
    if (stamp == p.config_stamp) return;
    p.config_stamp = stamp;
    const config::LoadReport report = p.store->load();
    if (!report.error.ok()) {
        // Refused (CFG-003): the running configuration stays.
        p.config_error = stamp == 0 ? to_utf8(config_path()) + " is missing" : report.error.to_string();
        p.log->warning("config", "the changed configuration file was refused; the previous one stays in force: " +
                                     p.config_error);
        return;
    }
    p.config_error.clear();
    const config::Config next = p.store->active();
    const config::ConfigChanges ch = config::compare(p.config, next);
    p.restart_needed = ch.restart_needed;
    if (!ch.any()) return;
    p.log->set_level(next.log_level);  // first, so that what follows is logged at the new level
    p.log->info("config", "configuration changed: exposures added " + std::to_string(ch.exposures_added.size()) +
                              ", removed " + std::to_string(ch.exposures_removed.size()) + ", changed " +
                              std::to_string(ch.exposures_changed.size()) + ", trace switched " +
                              std::to_string(ch.traces_changed.size()) + ", log level " +
                              log_level_name(next.log_level) +
                              (ch.restart_needed.empty() ? std::string()
                                                         : ", waiting for a restart: " +
                                                               std::to_string(ch.restart_needed.size())));
    // Applied at once: exposures (new opens see the new table first, then
    // sessions of removed or changed exposures end) and the logging level.
    for (Parts::LinkPart& lp : p.links) {
        if (!lp.exposures) continue;
        lp.exposures->set(next.exposures, lp.name);
        std::size_t n = 0;
        for (const config::Exposure& x : next.exposures) n += x.link == lp.name ? 1 : 0;
        p.log->debug("config", "link " + lp.name + ": " + std::to_string(n) + " exposure(s) in force");
    }
    std::size_t ended = 0;
    for (Parts::LinkPart& lp : p.links) {
        if (!lp.connector) continue;
        for (const std::vector<config::ExposureKey>* list : {&ch.exposures_removed, &ch.exposures_changed}) {
            for (const config::ExposureKey& k : *list) {
                if (k.link == lp.name) ended += lp.connector->end_sessions_of(from_utf8(k.server), kConfigChangedReason);
            }
        }
    }
    p.config.exposures = next.exposures;
    p.config.log_level = next.log_level;
    if (p.audit) {
        append_soon(p.audit,
                    security::AuditLog::line(
                        "config", {{"exposures_added", std::to_string(ch.exposures_added.size())},
                                   {"exposures_removed", std::to_string(ch.exposures_removed.size())},
                                   {"exposures_changed", std::to_string(ch.exposures_changed.size())},
                                   {"sessions_ended", std::to_string(ended)},
                                   {"log_level", log_level_name(next.log_level)},
                                   {"restart_needed", std::to_string(ch.restart_needed.size())}}));
    }
}

// WP-5.1 (LIC-001..003, ADR-0044). Runs on the supervisor thread, which alone
// changes the licence fields after the start; no lock is held while a link
// is stopped.
void Host::check_licence() {
    Parts& p = *parts_;
    const std::uint64_t stamp = file_stamp(licence_path());
    if (stamp != p.licence_stamp) {
        p.licence_stamp = stamp;
        p.licence = licence::check_node(licence_path(), p.identity->fingerprint(), licence::today_utc(),
                                        licence::product_public_key());
        log_licence(p, "changed");
        if (p.audit) {
            append_soon(p.audit, security::AuditLog::line(
                                     "licence", {{"event", "file changed"},
                                                 {"state", p.licence.valid ? "valid" : "not valid"},
                                                 {"licensee", p.licence.licence.licensee},
                                                 {"reason", p.licence.problem}}));
        }
    }
    const std::uint64_t now = now_ms();
    const bool ended = p.trial->ended(now);
    p.licence_view->set_features(licence::features_in_force(p.licence, ended));
    const std::vector<security::AuthorisedPeer> authorised = p.peers->list();
    for (Parts::LinkPart& lp : p.links) {
        // The link's peer: the one connected, or those it may connect to.
        std::vector<std::string> peers;
        const link::LinkStatus st = lp.link->status();
        if (!st.peer_fingerprint.empty()) {
            peers.push_back(st.peer_fingerprint);
        } else {
            peers.push_back(lp.peer_fingerprint);
            for (const security::AuthorisedPeer& a : authorised) {
                if (a.link == lp.name) peers.push_back(a.fingerprint);
            }
        }
        const bool covered = licence::link_covered(p.licence, peers);
        lp.licence_text = lp.trial_stopped ? std::string("trial ended")
                                           : licence::link_state_text(p.licence, covered, *p.trial, now);
        p.licence_view->set_text(lp.name, lp.licence_text);
        if (!ended || covered || lp.trial_stopped) continue;
        // The end of the trial session (LIC-002, TC-602): the link stops with
        // the reason; the host, the status items and the tools run on.
        lp.trial_stopped = true;
        lp.licence_text = "trial ended";
        p.licence_view->set_text(lp.name, lp.licence_text);
        const std::string message = licence::trial_ended_message(*p.trial);
        lp.start_error = message;
        p.log->error("licence", "link " + lp.name + ": " + message);
        if (p.audit) {
            append_soon(p.audit,
                        security::AuditLog::line("licence", {{"link", lp.name}, {"event", "trial ended"}}));
        }
        lp.link->stop();
        // Link::stop() reports no state change: the channel layer, the
        // facade and the connector are told here, as for a link going down.
        const link::Link::Handlers lh = lp.mux->link_handlers();
        if (lh.on_state) lh.on_state(link::LinkState::closed, message);
    }
}

void Host::log_licence(Parts& p, const char* when) {
    const licence::NodeLicence& n = p.licence;
    if (n.valid) {
        std::string text = std::string("licence (") + when + "): licensed to " + n.licence.licensee + " (" +
                           licence::feature_text(n.licence.features) + "), " +
                           (n.licence.expires.empty() ? std::string("no expiry") : "until " + n.licence.expires);
        if (n.days_left >= 0 && n.days_left <= licence::kWarnDays) {
            p.log->warning("licence", text + ": expires in " + std::to_string(n.days_left) + " days");
        } else {
            p.log->info("licence", text);
        }
    } else {
        p.log->warning("licence", std::string("licence (") + when + "): " +
                                      (n.present ? "the licence file is refused: " + n.problem
                                                 : std::string("no licence installed")) +
                                      "; links no licence covers run for the trial session of " +
                                      licence::duration_text(p.trial->length_ms()) + " from the service start");
    }
    if (n.test_key) p.log->warning("licence", licence::kTestKeyWarning);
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
    if (parts_) parts_->log->error("watchdog", what);  // WP-4.6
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
        l.set("state", str(lp.trial_stopped ? "stopped" : link::link_state_name(st.state)));
        l.set("licence", str(lp.licence_text));  // WP-5.1
        l.set("port", json::Value::make_integer(lp.link->listen_port()));
        l.set("peer_node", str(st.peer_node_id));
        l.set("peer_fingerprint", str(st.peer_fingerprint));
        // The peer's clock minus ours at connection (REL-010): shown, never
        // applied to data.
        l.set("clock_offset_ms", json::Value::make_integer(st.clock_offset_ms));
        l.set("last_error", str(lp.start_error.empty() ? st.last_error : lp.start_error));
        // For the monitor (DGN-007, WP-4.10, ADR-0042): the numbers the status
        // items show, and the sessions on each side.
        const bool up = st.state == link::LinkState::up;
        const std::uint64_t now = now_ms();
        l.set("rtt_ms", json::Value::make_integer(up ? static_cast<std::int64_t>(st.rtt_last_ms) : -1));
        l.set("reconnects", json::Value::make_integer(static_cast<std::int64_t>(st.reconnects)));
        l.set("queue_bytes", json::Value::make_integer(static_cast<std::int64_t>(lp.mux->queued_total())));
        l.set("up_time_s", json::Value::make_integer(up && st.up_since_ms != 0 && now >= st.up_since_ms
                                                          ? static_cast<std::int64_t>((now - st.up_since_ms) / 1000)
                                                          : 0));
        if (lp.facade) {
            const facade::Facade::Statistics fs = lp.facade->statistics();
            l.set("sessions", json::Value::make_integer(fs.sessions));
            l.set("groups", json::Value::make_integer(fs.groups));
            l.set("items", json::Value::make_integer(fs.items));
            l.set("update_rate", json::Value::make_integer(lp.facade->update_rate()));
        }
        if (lp.connector) {
            l.set("peer_sessions", json::Value::make_integer(static_cast<std::int64_t>(lp.connector->session_count())));
            l.set("parked", json::Value::make_integer(static_cast<std::int64_t>(lp.connector->parked_count())));
            l.set("buffered",
                  json::Value::make_integer(static_cast<std::int64_t>(lp.connector->buffer_totals().buffered)));
        }
        links.push_back(std::move(l));
    }
    doc.set("links", std::move(links));
    json::Value notes = json::Value::make_array();
    for (const std::string& n : parts_->notes) {
        notes.push_back(str(n));
    }
    doc.set("notes", std::move(notes));
    // WP-4.4: the logging level in force, a refused configuration file, and
    // the changed settings that wait for a restart.
    doc.set("log_level", str(log_level_name(parts_->config.log_level)));
    doc.set("config_error", str(parts_->config_error));
    json::Value restart = json::Value::make_array();
    for (const std::string& r : parts_->restart_needed) restart.push_back(str(r));
    doc.set("restart_needed", std::move(restart));
    // WP-5.1 (ADR-0044): the licence in force and the trial clock.
    {
        const licence::NodeLicence& n = parts_->licence;
        const std::uint64_t now = now_ms();
        const bool ended = parts_->trial->ended(now);
        json::Value lic = json::Value::make_object();
        lic.set("state", str(n.valid ? "licensed" : ended ? "trial ended" : "trial"));
        lic.set("problem", str(n.problem));
        if (!n.licence.id.empty()) {
            lic.set("id", str(n.licence.id));
            lic.set("licensee", str(n.licence.licensee));
            lic.set("features", str(licence::feature_text(n.licence.features)));
            lic.set("expires", str(n.licence.expires.empty() ? std::string("never") : n.licence.expires));
        }
        lic.set("days_left", json::Value::make_integer(n.days_left));
        lic.set("trial_length_s", json::Value::make_integer(static_cast<std::int64_t>(parts_->trial->length_ms() / 1000)));
        lic.set("trial_left_s", json::Value::make_integer(static_cast<std::int64_t>(parts_->trial->left_ms(now) / 1000)));
        lic.set("test_key", json::Value::make_bool(n.test_key));
        doc.set("licence", std::move(lic));
    }
    // Facade (M-06) and connector (M-07) follow in WP-2.1 and WP-2.2.
    config::write_file_atomic(status_path(), json::write(doc), std::wstring());
}

}  // namespace service
}  // namespace spancom
