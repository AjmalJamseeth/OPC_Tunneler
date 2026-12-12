// Configuration tool, windows (M-13, WP-4.2; CFG-002; Part 2, 7.1).
//
// One main window with a tab per window of Part 2, 7.1. Every button builds a
// command of the command line (actions.h), shows it in "Equivalent command",
// runs it and shows the answer. The tabs read the configuration only to fill
// their fields; they never write it themselves.
#include "cfgtool/ui.h"

#include <commctrl.h>

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "cfgtool/actions.h"
#include "cli/cli.h"
#include "core/config.h"
#include "core/config_store.h"
#include "core/log.h"
#include "core/text.h"
#include "service/host.h"
#include "service/service_control.h"

namespace spancom {
namespace cfgtool {

namespace {

const wchar_t* const kWindowClass = L"SpanComConfigTool";
const int kWidth = 920;
const int kHeight = 720;
const int kPageTop = 40;   // below the tab headers
const int kBottom = 470;   // where the command and answer boxes start
const UINT_PTR kLinkTestTimer = 1;
const UINT_PTR kMonitorTimer = 2;  // WP-4.10: the Monitor tab, once a second

std::wstring crlf(const std::string& utf8) {
    std::wstring t;
    for (wchar_t ch : from_utf8(utf8)) {
        if (ch == L'\n') t.push_back(L'\r');
        t.push_back(ch);
    }
    return t;
}

std::string text_of(HWND h) {
    const int n = GetWindowTextLengthW(h);
    if (n <= 0) {
        return std::string();
    }
    std::vector<wchar_t> buf(static_cast<std::size_t>(n) + 1);
    GetWindowTextW(h, buf.data(), n + 1);
    std::string s = to_utf8(std::wstring(buf.data()));
    const std::size_t b = s.find_first_not_of(" \t");
    const std::size_t e = s.find_last_not_of(" \t");
    return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
}

unsigned number_of(HWND h) {
    const std::string s = text_of(h);
    unsigned long v = 0;
    for (char ch : s) {
        if (ch < '0' || ch > '9' || v > 400000000ul) return 0xFFFFFFFFu;  // refused by the command
        v = v * 10 + static_cast<unsigned long>(ch - '0');
    }
    return static_cast<unsigned>(v);
}

class Tool {
public:
    Tool(HINSTANCE instance, const ToolOptions& options)
        : instance_(instance),
          options_(options),
          service_(options.service_name.empty() ? std::wstring(service::kServiceName)
                                                : options.service_name) {}

    int run();

    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

private:
    struct Page {
        std::wstring title;
        std::vector<HWND> controls;
        std::function<void()> refresh;
    };

    // ---- building
    HWND add(Page& p, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w,
             int h, int id = 0, DWORD ex = 0);
    HWND label(Page& p, const wchar_t* text, int x, int y, int w);
    HWND edit(Page& p, int x, int y, int w, const wchar_t* text = L"");
    HWND button(Page& p, const wchar_t* text, int x, int y, int w, std::function<void()> fn);
    HWND check(Page& p, const wchar_t* text, int x, int y, int w);
    HWND combo(Page& p, int x, int y, int w, const std::vector<const wchar_t*>& items,
               std::function<void()> on_change = std::function<void()>());
    HWND list(Page& p, int x, int y, int w, int h, std::function<void()> on_select = std::function<void()>());

    bool create_window();
    void build_overview();
    void build_role();
    void build_pairing();
    void build_exposures();
    void build_remotes();
    void build_links();
    void build_security();
    void build_later(const wchar_t* title, const wchar_t* text);
    void build_monitor();
    void refresh_monitor();
    void build_licence();  // WP-5.1
    void build_diagnostics();
    void start_link_test();
    void on_link_test_tick();

    // ---- running
    int act(const Words& words);
    void act_many(const std::vector<Words>& commands);
    void show(const std::wstring& command, const std::string& answer);
    void load_config();
    void refresh_all();
    void select(int index);
    void fill_link_fields();
    std::string selected(HWND combo_box) const;
    void on_command(int id, int code);

    HINSTANCE instance_;
    ToolOptions options_;
    std::wstring service_;
    HWND main_ = nullptr;
    HWND tab_ = nullptr;
    HWND command_ = nullptr;
    HWND answer_ = nullptr;
    HFONT font_ = nullptr;
    bool failed_ = false;
    std::vector<Page> pages_;
    int next_id_ = 1000;
    std::map<int, std::function<void()>> clicks_;
    std::map<int, std::function<void()>> changes_;
    config::Config cfg_;
    bool have_cfg_ = false;

    // Fields the handlers read.
    HWND overview_list_ = nullptr;
    HWND mon_list_ = nullptr, mon_server_ = nullptr;  // WP-4.10
    HWND lic_list_ = nullptr, lic_file_ = nullptr;    // WP-5.1
    int monitor_page_ = -1;
    int selected_ = 0;
    HWND node_name_ = nullptr, role_ = nullptr, log_level_ = nullptr;
    HWND ex_link_ = nullptr, ex_address_ = nullptr, ex_hours_ = nullptr, ex_file_ = nullptr;
    HWND im_file_ = nullptr, im_link_ = nullptr;
    HWND xp_list_ = nullptr, xp_link_ = nullptr, xp_server_ = nullptr, xp_rw_ = nullptr,
         xp_buffer_ = nullptr, xp_kind_ = nullptr, xp_pattern_ = nullptr;
    HWND rm_list_ = nullptr, rm_link_ = nullptr, rm_server_ = nullptr, rm_local_ = nullptr;
    HWND ln_pick_ = nullptr, ln_address_ = nullptr, ln_port_ = nullptr, ln_allow_ = nullptr,
         ln_fp_ = nullptr, ln_keepalive_ = nullptr, ln_missed_ = nullptr, ln_timeout_ = nullptr,
         ln_first_ = nullptr, ln_max_ = nullptr, ln_compress_ = nullptr;
    HWND sec_list_ = nullptr, sec_fp_ = nullptr;
    std::string link_test_link_;
    int link_test_ticks_ = 0;
};

// ------------------------------------------------------------- building

HWND Tool::add(Page& p, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w,
               int h, int id, DWORD ex) {
    HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | style, 16 + x, kPageTop + 8 + y, w, h, main_,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
    if (c == nullptr) {
        failed_ = true;
        return nullptr;
    }
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
    p.controls.push_back(c);
    return c;
}

HWND Tool::label(Page& p, const wchar_t* text, int x, int y, int w) {
    return add(p, L"STATIC", text, SS_LEFT, x, y + 3, w, 20);
}

HWND Tool::edit(Page& p, int x, int y, int w, const wchar_t* text) {
    return add(p, L"EDIT", text, ES_AUTOHSCROLL | WS_TABSTOP, x, y, w, 22, 0, WS_EX_CLIENTEDGE);
}

HWND Tool::button(Page& p, const wchar_t* text, int x, int y, int w, std::function<void()> fn) {
    const int id = next_id_++;
    clicks_[id] = std::move(fn);
    return add(p, L"BUTTON", text, BS_PUSHBUTTON | WS_TABSTOP, x, y, w, 24, id);
}

HWND Tool::check(Page& p, const wchar_t* text, int x, int y, int w) {
    return add(p, L"BUTTON", text, BS_AUTOCHECKBOX | WS_TABSTOP, x, y, w, 22);
}

HWND Tool::combo(Page& p, int x, int y, int w, const std::vector<const wchar_t*>& items,
                 std::function<void()> on_change) {
    const int id = next_id_++;
    if (on_change) changes_[id] = std::move(on_change);
    HWND c = add(p, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, x, y, w, 200, id);
    for (const wchar_t* item : items) {
        SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
    }
    return c;
}

HWND Tool::list(Page& p, int x, int y, int w, int h, std::function<void()> on_select) {
    const int id = next_id_++;
    if (on_select) changes_[id] = std::move(on_select);
    return add(p, L"LISTBOX", L"", LBS_NOINTEGRALHEIGHT | LBS_NOTIFY | WS_VSCROLL | WS_HSCROLL | WS_TABSTOP, x,
               y, w, h, id, WS_EX_CLIENTEDGE);
}

void list_set(HWND box, const std::vector<std::wstring>& lines) {
    SendMessageW(box, LB_RESETCONTENT, 0, 0);
    int widest = 0;
    for (const std::wstring& l : lines) {
        SendMessageW(box, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(l.c_str()));
        widest = std::max(widest, static_cast<int>(l.size()) * 7);
    }
    SendMessageW(box, LB_SETHORIZONTALEXTENT, static_cast<WPARAM>(widest), 0);
}

int list_index(HWND box) {
    return static_cast<int>(SendMessageW(box, LB_GETCURSEL, 0, 0));
}

void set_text(HWND h, const std::string& utf8) { SetWindowTextW(h, from_utf8(utf8).c_str()); }

void combo_select(HWND c, const std::string& value) {
    const LRESULT i = SendMessageW(c, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                                   reinterpret_cast<LPARAM>(from_utf8(value).c_str()));
    SendMessageW(c, CB_SETCURSEL, i == CB_ERR ? static_cast<WPARAM>(-1) : static_cast<WPARAM>(i), 0);
}

std::string Tool::selected(HWND c) const {
    const LRESULT i = SendMessageW(c, CB_GETCURSEL, 0, 0);
    if (i == CB_ERR) {
        return std::string();
    }
    wchar_t buf[256] = {};
    if (SendMessageW(c, CB_GETLBTEXTLEN, static_cast<WPARAM>(i), 0) >= 255) {
        return std::string();
    }
    SendMessageW(c, CB_GETLBTEXT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(buf));
    return to_utf8(buf);
}

void Tool::build_overview() {
    Page p;
    p.title = L"Overview";
    overview_list_ = list(p, 0, 0, 860, 360);
    button(p, L"Refresh", 0, 368, 100, [this] { refresh_all(); });
    p.refresh = [this] {
        std::vector<std::wstring> lines;
        for (const Row& r : overview(options_.root, service_)) {
            lines.push_back(from_utf8(r.label + ":  " + r.value));
        }
        list_set(overview_list_, lines);
    };
    pages_.push_back(p);
}

void Tool::build_role() {
    Page p;
    p.title = L"Role and service";
    label(p, L"Node name", 0, 0, 140);
    node_name_ = edit(p, 150, 0, 300);
    button(p, L"Set", 460, 0, 80, [this] { act(config_set("node.name", text_of(node_name_))); });
    label(p, L"Role", 0, 34, 140);
    role_ = combo(p, 150, 34, 300, {L"server-side", L"client-side", L"both"});
    button(p, L"Set", 460, 34, 80, [this] { act(config_set("node.role", selected(role_))); });
    label(p, L"Log level", 0, 68, 140);
    log_level_ = combo(p, 150, 68, 300, {L"error", L"warning", L"info", L"debug", L"trace"});
    button(p, L"Set", 460, 68, 80, [this] { act(config_set("service.log_level", selected(log_level_))); });
    label(p, L"Windows service (administrator rights needed for install, start, stop, remove)", 0, 120, 700);
    const wchar_t* const verbs[] = {L"install", L"start", L"stop", L"remove", L"status"};
    int x = 0;
    for (const wchar_t* v : verbs) {
        const std::wstring verb = v;
        button(p, v, x, 148, 100, [this, verb] { act(service_action(verb, options_.service_name)); });
        x += 110;
    }
    button(p, L"Show firewall rule", 0, 190, 150, [this] { act(check_firewall(std::string())); });
    button(p, L"Apply firewall rule", 160, 190, 150, [this] { act(service_firewall(std::string())); });
    button(p, L"Pre-flight check", 320, 190, 150, [this] { act(check_preflight()); });
    label(p, L"The pre-flight check tests the service account's rights on each exposed OPC server.", 0, 224, 700);
    p.refresh = [this] {
        if (!have_cfg_) return;
        set_text(node_name_, cfg_.node_name);
        combo_select(role_, config::role_name(cfg_.role));
        combo_select(log_level_, log_level_name(cfg_.log_level));
    };
    pages_.push_back(p);
}

void Tool::build_pairing() {
    // The pairing wizard (CFG-004, WP-4.3): numbered steps, each a command.
    Page p;
    p.title = L"Pairing";
    label(p, L"On the listening node (usually the server side): export", 0, 0, 500);
    button(p, L"1. Pre-flight check", 0, 26, 150, [this] { act(check_preflight()); });
    label(p, L"2. Link", 170, 30, 50);
    ex_link_ = edit(p, 220, 28, 150);
    label(p, L"Address", 385, 30, 60);
    ex_address_ = edit(p, 445, 28, 160);
    label(p, L"Hours", 620, 30, 45);
    ex_hours_ = edit(p, 665, 28, 50, L"24");
    button(p, L"3. Show firewall rule", 0, 60, 150, [this] { act(check_firewall(text_of(ex_link_))); });
    button(p, L"Apply firewall rule", 160, 60, 150, [this] { act(service_firewall(text_of(ex_link_))); });
    label(p, L"4. File", 330, 64, 50);
    ex_file_ = edit(p, 385, 62, 330);
    button(p, L"Export", 725, 60, 120, [this] {
        act(pair_export(text_of(ex_link_), text_of(ex_address_), number_of(ex_hours_),
                        from_utf8(text_of(ex_file_))));
    });
    label(p, L"5. Read this node's fingerprint (in the answer below) to the person on the other node.", 0, 96, 800);

    label(p, L"On the other node: import", 0, 140, 500);
    label(p, L"1. File", 0, 170, 60);
    im_file_ = edit(p, 70, 168, 520);
    button(p, L"Read the file", 600, 166, 120, [this] {
        std::vector<Row> rows;
        std::string reason;
        std::string text;
        if (pairing_summary(from_utf8(text_of(im_file_)), &rows, &reason)) {
            text = "2. Compare the fingerprint with the one read out from the other node:\n";
            for (const Row& r : rows) text += "  " + r.label + ": " + r.value + "\n";
            text += "If they are the same, import.\n";
        } else {
            text = "This file cannot be used: " + reason + "\n";
        }
        show(L"(reading the file; no command)", text);
    });
    label(p, L"3. Link name (optional)", 0, 204, 150);
    im_link_ = edit(p, 160, 202, 200);
    button(p, L"Import", 370, 200, 120,
           [this] { act(pair_import(from_utf8(text_of(im_file_)), text_of(im_link_))); });
    button(p, L"4. Test link", 500, 200, 120, [this] { start_link_test(); });
    label(p, L"The service must run for the test (Role and service: start). The test waits up to 30 s.", 0, 236,
          800);
    p.refresh = [this] {
        if (!have_cfg_ || GetWindowTextLengthW(ex_link_) > 0) return;
        for (const config::Link& l : cfg_.links) {
            if (l.mode == config::LinkMode::listen) {
                set_text(ex_link_, l.name);
                break;
            }
        }
    };
    pages_.push_back(p);
}

void Tool::start_link_test() {
    link_test_link_ = text_of(im_link_);
    link_test_ticks_ = 0;
    show(command_text(with_data(check_link(link_test_link_), options_.root)), "waiting for the link...\n");
    SetTimer(main_, kLinkTestTimer, 1000, nullptr);
}

void Tool::on_link_test_tick() {
    const Outcome o = cfgtool::run(check_link(link_test_link_), options_.root);
    ++link_test_ticks_;
    if (o.code == cli::kExitOk || link_test_ticks_ >= 30) {
        KillTimer(main_, kLinkTestTimer);
        show(o.command, o.output + (o.code == cli::kExitOk ? "The link is up.\n"
                                                           : "The link did not come up in 30 s; see the state "
                                                             "and last error above, and the pre-flight check.\n"));
        refresh_all();
    }
}

void Tool::build_exposures() {
    Page p;
    p.title = L"Exposures";
    xp_list_ = list(p, 0, 0, 860, 170, [this] {
        const int i = list_index(xp_list_);
        if (have_cfg_ && i >= 0 && static_cast<std::size_t>(i) < cfg_.exposures.size()) {
            set_text(xp_link_, cfg_.exposures[static_cast<std::size_t>(i)].link);
            set_text(xp_server_, cfg_.exposures[static_cast<std::size_t>(i)].server);
        }
    });
    label(p, L"Link", 0, 182, 60);
    xp_link_ = edit(p, 70, 182, 180);
    label(p, L"OPC server (ProgID)", 270, 182, 130);
    xp_server_ = edit(p, 400, 182, 300);
    xp_rw_ = check(p, L"Allow writes", 0, 216, 150);
    label(p, L"Buffer MiB (0: off)", 170, 216, 130);
    xp_buffer_ = edit(p, 300, 216, 70, L"0");
    button(p, L"Add", 400, 214, 90, [this] {
        act(expose_add(text_of(xp_link_), text_of(xp_server_),
                       SendMessageW(xp_rw_, BM_GETCHECK, 0, 0) == BST_CHECKED, number_of(xp_buffer_)));
    });
    button(p, L"Remove", 500, 214, 90, [this] { act(expose_remove(text_of(xp_link_), text_of(xp_server_))); });
    label(p, L"Item rules: list", 0, 260, 110);
    xp_kind_ = combo(p, 110, 260, 100, {L"browse", L"read", L"write"});
    label(p, L"pattern", 220, 260, 60);
    xp_pattern_ = edit(p, 280, 260, 250);
    button(p, L"Add rule", 540, 258, 100, [this] {
        act(expose_rule(text_of(xp_link_), text_of(xp_server_), selected(xp_kind_), "add", text_of(xp_pattern_)));
    });
    button(p, L"Remove rule", 650, 258, 100, [this] {
        act(expose_rule(text_of(xp_link_), text_of(xp_server_), selected(xp_kind_), "remove",
                        text_of(xp_pattern_)));
    });
    button(p, L"Clear list", 760, 258, 100, [this] {
        act(expose_rule(text_of(xp_link_), text_of(xp_server_), selected(xp_kind_), "clear", std::string()));
    });
    label(p, L"* any characters, ? one character, ! in front denies; an empty list allows nothing.", 0, 296, 700);
    button(p, L"Pre-flight check", 0, 320, 150, [this] { act(check_preflight()); });
    label(p, L"(rights of the service account on each exposed server)", 160, 324, 500);
    p.refresh = [this] {
        std::vector<std::wstring> lines;
        if (have_cfg_) {
            for (const config::Exposure& x : cfg_.exposures) {
                std::string l = x.link + "  " + x.server + "  " + (x.read_only ? "read-only" : "read-write");
                if (x.buffer.enabled) l += "  buffer " + std::to_string(x.buffer.max_mb) + " MiB";
                if (x.has_rules) {
                    auto j = [](const std::vector<std::string>& v) {
                        std::string s;
                        for (const std::string& e : v) s += (s.empty() ? "" : " ") + e;
                        return s.empty() ? std::string("(nothing)") : s;
                    };
                    l += "  browse: " + j(x.rules.browse) + "  read: " + j(x.rules.read) + "  write: " +
                         j(x.rules.write);
                }
                lines.push_back(from_utf8(l));
            }
        }
        list_set(xp_list_, lines);
    };
    pages_.push_back(p);
}

void Tool::build_remotes() {
    Page p;
    p.title = L"Remote servers";
    rm_list_ = list(p, 0, 0, 860, 200, [this] {
        const int i = list_index(rm_list_);
        if (have_cfg_ && i >= 0 && static_cast<std::size_t>(i) < cfg_.remotes.size()) {
            const config::Remote& r = cfg_.remotes[static_cast<std::size_t>(i)];
            set_text(rm_link_, r.link);
            set_text(rm_server_, r.server);
            set_text(rm_local_, r.local_progid);
        }
    });
    label(p, L"Link", 0, 212, 140);
    rm_link_ = edit(p, 150, 212, 200);
    label(p, L"Server on the peer", 0, 244, 140);
    rm_server_ = edit(p, 150, 244, 300);
    label(p, L"Local ProgID (optional)", 0, 276, 140);
    rm_local_ = edit(p, 150, 276, 300);
    button(p, L"Add", 470, 274, 90,
           [this] { act(remote_add(text_of(rm_link_), text_of(rm_server_), text_of(rm_local_))); });
    button(p, L"Remove", 570, 274, 90, [this] { act(remote_remove(text_of(rm_link_), text_of(rm_server_))); });
    p.refresh = [this] {
        std::vector<std::wstring> lines;
        if (have_cfg_) {
            for (const config::Remote& r : cfg_.remotes) {
                lines.push_back(from_utf8(r.link + "  " + r.server + "  shown here as " + r.local_progid));
            }
        }
        list_set(rm_list_, lines);
    };
    pages_.push_back(p);
}

void Tool::build_links() {
    Page p;
    p.title = L"Link settings";
    label(p, L"Link", 0, 0, 160);
    ln_pick_ = combo(p, 170, 0, 250, {}, [this] { fill_link_fields(); });
    const struct {
        const wchar_t* text;
        HWND* field;
    } fields[] = {
        {L"Address", &ln_address_},          {L"Port (0: 4855)", &ln_port_},
        {L"Allow (comma list)", &ln_allow_}, {L"Peer fingerprint", &ln_fp_},
        {L"Keep-alive (ms)", &ln_keepalive_}, {L"Missed keep-alives", &ln_missed_},
        {L"Call time-out (ms)", &ln_timeout_}, {L"Reconnect first (ms)", &ln_first_},
        {L"Reconnect max (ms)", &ln_max_},
    };
    int y = 34;
    for (const auto& f : fields) {
        label(p, f.text, 0, y, 160);
        *f.field = edit(p, 170, y, f.field == &ln_fp_ || f.field == &ln_allow_ ? 520 : 250);
        y += 30;
    }
    ln_compress_ = check(p, L"Compression", 170, y, 200);
    button(p, L"Apply", 170, y + 34, 100, [this] {
        const std::string name = selected(ln_pick_);
        for (const config::Link& l : cfg_.links) {
            if (l.name != name) continue;
            config::Link after = l;
            after.address = text_of(ln_address_);
            after.port = static_cast<std::uint16_t>(std::min(number_of(ln_port_), 65535u));
            after.allow.clear();
            std::string allow = text_of(ln_allow_);
            std::string cur;
            for (char ch : allow + ",") {
                if (ch == ',') {
                    const std::size_t b = cur.find_first_not_of(' ');
                    if (b != std::string::npos) after.allow.push_back(cur.substr(b, cur.find_last_not_of(' ') - b + 1));
                    cur.clear();
                } else {
                    cur.push_back(ch);
                }
            }
            after.peer_fingerprint = text_of(ln_fp_);
            after.keepalive_ms = number_of(ln_keepalive_);
            after.missed = number_of(ln_missed_);
            after.call_timeout_ms = number_of(ln_timeout_);
            after.reconnect.first_ms = number_of(ln_first_);
            after.reconnect.max_ms = number_of(ln_max_);
            after.compression = SendMessageW(ln_compress_, BM_GETCHECK, 0, 0) == BST_CHECKED;
            act_many(link_changes(l, after));
            return;
        }
        show(std::wstring(), "choose a link first");
    });
    label(p, L"Values outside their range are refused with the range; nothing is changed then.", 0, y + 70, 700);
    p.refresh = [this] {
        const std::string keep = selected(ln_pick_);
        SendMessageW(ln_pick_, CB_RESETCONTENT, 0, 0);
        if (have_cfg_) {
            for (const config::Link& l : cfg_.links) {
                SendMessageW(ln_pick_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(from_utf8(l.name).c_str()));
            }
        }
        combo_select(ln_pick_, keep);
        if (SendMessageW(ln_pick_, CB_GETCURSEL, 0, 0) == CB_ERR) {
            SendMessageW(ln_pick_, CB_SETCURSEL, 0, 0);
        }
        fill_link_fields();
    };
    pages_.push_back(p);
}

void Tool::fill_link_fields() {
    const std::string name = selected(ln_pick_);
    for (const config::Link& l : cfg_.links) {
        if (!have_cfg_ || l.name != name) continue;
        std::string allow;
        for (const std::string& a : l.allow) allow += (allow.empty() ? "" : ",") + a;
        set_text(ln_address_, l.address);
        set_text(ln_port_, std::to_string(l.port));
        set_text(ln_allow_, allow);
        set_text(ln_fp_, l.peer_fingerprint);
        set_text(ln_keepalive_, std::to_string(l.keepalive_ms));
        set_text(ln_missed_, std::to_string(l.missed));
        set_text(ln_timeout_, std::to_string(l.call_timeout_ms));
        set_text(ln_first_, std::to_string(l.reconnect.first_ms));
        set_text(ln_max_, std::to_string(l.reconnect.max_ms));
        SendMessageW(ln_compress_, BM_SETCHECK, l.compression ? BST_CHECKED : BST_UNCHECKED, 0);
    }
}

void Tool::build_security() {
    Page p;
    p.title = L"Security";
    sec_list_ = list(p, 0, 0, 860, 260, [this] {
        const int i = list_index(sec_list_);
        if (i < 0) return;
        wchar_t buf[512] = {};
        if (SendMessageW(sec_list_, LB_GETTEXTLEN, static_cast<WPARAM>(i), 0) >= 511) return;
        SendMessageW(sec_list_, LB_GETTEXT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(buf));
        const std::wstring line = buf;
        if (line.size() > 64 && line[64] == L' ') SetWindowTextW(sec_fp_, line.substr(0, 64).c_str());
    });
    label(p, L"Fingerprint", 0, 272, 100);
    sec_fp_ = edit(p, 100, 272, 520);
    button(p, L"Revoke", 630, 270, 100, [this] { act(pair_revoke(text_of(sec_fp_))); });
    button(p, L"Refresh", 740, 270, 100, [this] { refresh_all(); });
    label(p, L"A revoked peer is refused at its next connection; a running service applies it after a restart "
             L"(at once with WP-4.4).",
          0, 306, 860);
    p.refresh = [this] {
        // The list as the command line shows it (pair list only reads).
        std::string out;
        cli::run(with_data({L"pair", L"list"}, options_.root), &out);
        std::vector<std::wstring> lines;
        std::size_t s = 0;
        while (s < out.size()) {
            const std::size_t e = out.find('\n', s);
            lines.push_back(from_utf8(out.substr(s, e == std::string::npos ? std::string::npos : e - s)));
            s = e == std::string::npos ? out.size() : e + 1;
        }
        list_set(sec_list_, lines);
    };
    pages_.push_back(p);
}

void Tool::build_diagnostics() {
    Page p;
    p.title = L"Diagnostics";
    button(p, L"Pre-flight check", 0, 0, 150, [this] { act(check_preflight()); });
    button(p, L"Firewall rule", 160, 0, 150, [this] { act(check_firewall(std::string())); });
    button(p, L"Link state", 320, 0, 150, [this] { act(check_link(std::string())); });
    button(p, L"DCOM check", 480, 0, 150, [this] { act(check_dcom()); });  // WP-4.7
    button(p, L"Support bundle", 640, 0, 150, [this] { act(support_bundle()); });  // WP-4.8
    label(p, L"The support bundle is written to data\\support; it never holds keys, tokens or crash dumps. The "
             L"service log and the trace are in data\\logs (spancom log tail, spancom log trace).",
          0, 40, 860);
    pages_.push_back(p);
}

// The live monitor (DGN-007, WP-4.10, ADR-0042): read from the service's
// status file once a second while the tab is shown.
void Tool::build_monitor() {
    Page p;
    p.title = L"Monitor";
    mon_list_ = list(p, 0, 0, 860, 330);
    label(p, L"Exposure (server ProgID):", 0, 342, 170);
    mon_server_ = edit(p, 175, 340, 300);
    button(p, L"Trace on", 485, 338, 100, [this] { act(log_trace(text_of(mon_server_), true)); refresh_monitor(); });
    button(p, L"Trace off", 595, 338, 100, [this] { act(log_trace(text_of(mon_server_), false)); refresh_monitor(); });
    p.refresh = [this] { refresh_monitor(); };
    monitor_page_ = static_cast<int>(pages_.size());
    pages_.push_back(p);
}

void Tool::refresh_monitor() {
    std::vector<std::wstring> lines;
    for (const Row& r : monitor(options_.root)) lines.push_back(from_utf8(r.label + ":  " + r.value));
    list_set(mon_list_, lines);
}

// The Licence tab (Part 2, 7.1; WP-5.1, ADR-0044): licensee, features, nodes,
// expiry, the trial time left; loading a licence file, which is checked
// against this node first and refused with the reason.
void Tool::build_licence() {
    Page p;
    p.title = L"Licence";
    lic_list_ = list(p, 0, 0, 860, 250);
    label(p, L"Licence file:", 0, 266, 90);
    lic_file_ = edit(p, 95, 264, 525);
    button(p, L"Load licence", 630, 262, 110, [this] {
        act(licence_load(from_utf8(text_of(lic_file_))));
        refresh_all();
    });
    button(p, L"Refresh", 750, 262, 90, [this] { refresh_all(); });
    label(p, L"Without a licence the tunnel runs fully for 2 hours from each service start; then the links no "
             L"licence covers stop until the service is restarted. Give this node's fingerprint when ordering "
             L"a licence.",
          0, 300, 860);
    p.refresh = [this] {
        std::vector<std::wstring> lines;
        for (const Row& r : licence_rows(options_.root)) lines.push_back(from_utf8(r.label + ":  " + r.value));
        list_set(lic_list_, lines);
    };
    pages_.push_back(p);
}

void Tool::build_later(const wchar_t* title, const wchar_t* text) {
    Page p;
    p.title = title;
    label(p, text, 0, 0, 860);
    pages_.push_back(p);
}

bool Tool::create_window() {
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = &Tool::proc;
    wc.hInstance = instance_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kWindowClass;
    if (RegisterClassExW(&wc) == 0) {
        return false;
    }
    main_ = CreateWindowExW(0, kWindowClass, L"SpanCOM OPC Tunneler - Configuration",
                            WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, CW_USEDEFAULT,
                            CW_USEDEFAULT, kWidth, kHeight, nullptr, nullptr, instance_, this);
    if (main_ == nullptr) {
        return false;
    }
    font_ = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    tab_ = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 8, 8, kWidth - 30,
                           kBottom - 16, main_, nullptr, instance_, nullptr);
    HWND l1 = CreateWindowExW(0, L"STATIC", L"Equivalent command (copy it into a script):", WS_CHILD | WS_VISIBLE,
                              8, kBottom, 400, 20, main_, nullptr, instance_, nullptr);
    command_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                               WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_READONLY | ES_MULTILINE, 8,
                               kBottom + 20, kWidth - 30, 44, main_, nullptr, instance_, nullptr);
    HWND l2 = CreateWindowExW(0, L"STATIC", L"Answer:", WS_CHILD | WS_VISIBLE, 8, kBottom + 70, 400, 20, main_,
                              nullptr, instance_, nullptr);
    answer_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                              WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL,
                              8, kBottom + 90, kWidth - 30, kHeight - kBottom - 140, main_, nullptr, instance_,
                              nullptr);
    if (tab_ == nullptr || command_ == nullptr || answer_ == nullptr || l1 == nullptr || l2 == nullptr) {
        return false;
    }
    for (HWND h : {tab_, command_, answer_, l1, l2}) {
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
    }
    build_overview();
    build_role();
    build_pairing();
    build_exposures();
    build_remotes();
    build_links();
    build_security();
    build_monitor();
    build_diagnostics();
    build_licence();
    for (std::size_t i = 0; i < pages_.size(); ++i) {
        TCITEMW item = {};
        item.mask = TCIF_TEXT;
        item.pszText = const_cast<wchar_t*>(pages_[i].title.c_str());
        if (SendMessageW(tab_, TCM_INSERTITEMW, i, reinterpret_cast<LPARAM>(&item)) < 0) {
            failed_ = true;
        }
    }
    SetTimer(main_, kMonitorTimer, 1000, nullptr);  // WP-4.10; refreshes only while the Monitor tab is shown
    return !failed_;
}

// -------------------------------------------------------------- running

void Tool::show(const std::wstring& command, const std::string& answer) {
    SetWindowTextW(command_, command.c_str());
    SetWindowTextW(answer_, crlf(answer).c_str());
}

int Tool::act(const Words& words) {
    HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    const Outcome o = cfgtool::run(words, options_.root);
    SetCursor(old);
    show(o.command, o.output + (o.code == cli::kExitOk ? "" : "(exit code " + std::to_string(o.code) + ")\n"));
    refresh_all();
    return o.code;
}

void Tool::act_many(const std::vector<Words>& commands) {
    if (commands.empty()) {
        show(std::wstring(), "nothing changed");
        return;
    }
    std::wstring all;
    std::string answers;
    for (const Words& w : commands) {
        const Outcome o = cfgtool::run(w, options_.root);
        all += (all.empty() ? L"" : L"\r\n") + o.command;
        answers += o.output;
        if (o.code != cli::kExitOk) {
            answers += "(exit code " + std::to_string(o.code) + "; the remaining changes were not made)\n";
            break;
        }
    }
    show(all, answers);
    refresh_all();
}

void Tool::load_config() {
    have_cfg_ = false;
    const std::wstring root = options_.root.empty() ? service::Host::default_data_root() : options_.root;
    Result<std::string> text = config::read_file(root + L"\\config.json", 4u * 1024u * 1024u);
    config::ConfigError ce;
    config::Config c;
    if (text.ok() && config::parse(text.value(), &c, &ce)) {
        cfg_ = c;
        have_cfg_ = true;
    }
}

void Tool::refresh_all() {
    load_config();
    for (Page& p : pages_) {
        if (p.refresh) p.refresh();
    }
}

void Tool::select(int index) {
    selected_ = index;
    if (index == monitor_page_) refresh_monitor();
    for (std::size_t i = 0; i < pages_.size(); ++i) {
        for (HWND c : pages_[i].controls) {
            ShowWindow(c, static_cast<int>(i) == index ? SW_SHOW : SW_HIDE);
        }
    }
}

void Tool::on_command(int id, int code) {
    if (code == BN_CLICKED) {
        const auto it = clicks_.find(id);
        if (it != clicks_.end()) it->second();
        return;
    }
    // CBN_SELCHANGE and LBN_SELCHANGE have the same value (1).
    if (code == CBN_SELCHANGE) {
        const auto it = changes_.find(id);
        if (it != changes_.end()) it->second();
    }
}

LRESULT CALLBACK Tool::proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        const CREATESTRUCTW* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    }
    Tool* self = reinterpret_cast<Tool*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    // No exception may leave a window procedure (it returns into Windows).
    try {
        switch (msg) {
        case WM_COMMAND:
            if (self != nullptr && lp != 0) self->on_command(LOWORD(wp), HIWORD(wp));
            return 0;
        case WM_NOTIFY: {
            const NMHDR* n = reinterpret_cast<const NMHDR*>(lp);
            if (self != nullptr && n != nullptr && n->hwndFrom == self->tab_ && n->code == TCN_SELCHANGE) {
                self->select(static_cast<int>(SendMessageW(self->tab_, TCM_GETCURSEL, 0, 0)));
            }
            return 0;
        }
        case WM_TIMER:
            if (self != nullptr && wp == kLinkTestTimer) self->on_link_test_tick();
            if (self != nullptr && wp == kMonitorTimer && self->selected_ == self->monitor_page_) {
                self->refresh_monitor();
            }
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            break;
        }
    } catch (...) {
        if (self != nullptr) self->show(std::wstring(), "internal error in the configuration tool");
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int Tool::run() {
    INITCOMMONCONTROLSEX icc = {};
    icc.dwSize = sizeof icc;
    icc.dwICC = ICC_TAB_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);
    if (!create_window()) {
        if (main_ != nullptr) DestroyWindow(main_);
        return 1;
    }
    refresh_all();
    select(0);
    if (options_.self_test) {
        // Every tab shown in turn (hidden window), and one action, so that the
        // equivalent command box is known to work.
        bool ok = true;
        for (std::size_t i = 0; i < pages_.size(); ++i) {
            SendMessageW(tab_, TCM_SETCURSEL, i, 0);
            select(static_cast<int>(i));
            ok = ok && !pages_[i].controls.empty() && IsWindowVisible(pages_[i].controls[0]) == FALSE &&
                 (GetWindowLongW(pages_[i].controls[0], GWL_STYLE) & WS_VISIBLE) != 0;
        }
        act(service_action(L"status", options_.service_name));
        const int n = GetWindowTextLengthW(command_);
        std::vector<wchar_t> buf(static_cast<std::size_t>(n) + 1);
        GetWindowTextW(command_, buf.data(), n + 1);
        ok = ok && std::wstring(buf.data()).compare(0, 8, L"spancom ") == 0;
        DestroyWindow(main_);
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            DispatchMessageW(&m);
        }
        return ok && !failed_ ? 0 : 1;
    }
    ShowWindow(main_, SW_SHOW);
    UpdateWindow(main_);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(main_, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    return 0;
}

}  // namespace

int run_tool(HINSTANCE instance, const ToolOptions& options) {
    Tool tool(instance, options);
    return tool.run();
}

}  // namespace cfgtool
}  // namespace spancom
