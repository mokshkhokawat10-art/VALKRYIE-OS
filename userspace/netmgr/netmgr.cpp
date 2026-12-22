// The Network Manager (ROADMAP 12.11, include/netmgr/netmgr.hpp). Everything shown
// is read again at each redraw, once a second and faster while a tool runs; the
// tools run in a thread of their own (sys/net.hpp, probes), so the window stays
// alive while a host does not answer.

#include "netmgr/netmgr.hpp"

#include <stddef.h>
#include <stdint.h>

#include "apps/ui.hpp"
#include "lib/fixed_string.hpp"
#include "lib/inet.hpp"
#include "lib/string_view.hpp"
#include "sys/gui.hpp"
#include "sys/net.hpp"
#include "sys/process.hpp"
#include "sys/system.hpp"
#include "sys/types.hpp"

namespace valk::netmgr {

namespace {

using namespace apps::ui;
namespace net = sys::net;

constexpr size_t kMaxInterfaces = 8;
constexpr uint64_t kRefreshMs = 1000;
constexpr uint64_t kProbeRefreshMs = 200;
constexpr uint64_t kPollMs = 50;
constexpr int32_t kListWidth = 220;
constexpr int32_t kRowHeight = 2 * kLine + 8;
constexpr int32_t kLabelColumns = 12;
constexpr int32_t kToolLines = 9;
constexpr int32_t kFieldWidth = 280;
constexpr Color kAmber = rgb(0xF5, 0xB7, 0x4A);

enum Tab : int32_t { kInterface = 0, kCaches, kSockets, kCounters, kTabCount };
enum Bar : int32_t { kRenew = 0, kSwitch };
enum Tool : int32_t { kPing = 0, kLookup, kDiagnose, kStop };

using HostInput = LineInput<100>;
using Line = lib::FixedString<120>;

struct State {
    Window m_window = sys::gui::kNoWindow;
    size_t m_count = 0;       // interfaces
    int32_t m_selected = 0;
    int32_t m_tab = kInterface;
    size_t m_scroll = 0;      // of the caches, sockets and counters
    Button m_bar[2] = {{{}, "Renew DHCP"}, {{}, "Switch off"}};
    Button m_tabs[kTabCount] = {{{}, "Interface"}, {{}, "ARP & DNS"}, {{}, "Sockets"},
                                {{}, "Counters"}};
    Button m_tools[4] = {{{}, "Ping"}, {{}, "Look up"}, {{}, "Diagnose"}, {{}, "Stop"}};
    int32_t m_hot_bar = -1;
    int32_t m_hot_tab = -1;
    int32_t m_hot_tool = -1;
    HostInput m_host;
    lib::FixedString<96> m_message;
    bool m_message_error = false;
};

constinit State state;
constinit bool running = false;
// Read again at each redraw; too large for the stack together.
constinit net::Interface shown = {};

template <size_t N>
[[nodiscard]] constexpr lib::StringView field(const char (&chars)[N]) {
    return view_of(chars, N);
}

void set_message(bool error, lib::StringView message) {
    state.m_message.clear();
    state.m_message.append(message);
    state.m_message_error = error;
}

// The selected interface into `shown`.
[[nodiscard]] bool load_selected() {
    return net::interface_info(static_cast<size_t>(state.m_selected), shown) == sys::Status::kOk;
}

void count_interfaces() {
    state.m_count = 0;
    while (state.m_count < kMaxInterfaces &&
           net::interface_info(state.m_count, shown) == sys::Status::kOk) {
        ++state.m_count;
    }
}

// ---- Layout ---------------------------------------------------------------------------------

struct Layout {
    int32_t m_width = 0;
    int32_t m_height = 0;
    Rect m_list;
    Rect m_details;
    Rect m_host;
    Rect m_results;
    int32_t m_status_y = 0;
};

[[nodiscard]] Layout layout() {
    Layout l;
    if (sys::gui::client_size(state.m_window, l.m_width, l.m_height) != sys::Status::kOk) {
        return l;
    }
    static_cast<void>(lay_out_buttons(state.m_bar, kMargin, kMargin));
    const int32_t top = 2 * kMargin + kButtonHeight;
    l.m_status_y = l.m_height - kMargin - kGlyphHeight;
    const int32_t results_height = kToolLines * kLine + 8;
    const int32_t results_y = l.m_status_y - kMargin / 2 - results_height;
    const int32_t tools_y = results_y - 6 - kButtonHeight;
    const int32_t bottom = tools_y - kMargin;
    l.m_list = Rect{kMargin, top, kListWidth, bottom - top};
    const int32_t right_x = 2 * kMargin + kListWidth;
    static_cast<void>(lay_out_buttons(state.m_tabs, right_x, top));
    const int32_t details_y = top + kButtonHeight;
    l.m_details = Rect{right_x, details_y, l.m_width - right_x - kMargin, bottom - details_y};
    l.m_host = Rect{kMargin + 5 * kGlyphWidth + 4, tools_y, kFieldWidth, kButtonHeight};
    static_cast<void>(
        lay_out_buttons(state.m_tools, l.m_host.m_x + l.m_host.m_width + 8, tools_y));
    l.m_results = Rect{kMargin, results_y, l.m_width - 2 * kMargin, results_height};
    return l;
}

[[nodiscard]] size_t rows_of(const Rect& r) {
    return r.m_height > kLine + 8 ? static_cast<size_t>((r.m_height - 8) / kLine) : 1;
}

// ---- Drawing --------------------------------------------------------------------------------

[[nodiscard]] Color health(const net::Interface& i) {
    if (!i.m_present || !i.m_link) {
        return kError;
    }
    return !i.m_up ? kDim : i.m_address == 0 ? kAmber : kGood;
}

[[nodiscard]] lib::StringView condition(const net::Interface& i) {
    if (!i.m_present) {
        return "detached";
    }
    if (!i.m_up) {
        return "switched off";
    }
    if (!i.m_link) {
        return "no link";
    }
    return i.m_address == 0 ? "no address" : "connected";
}

void draw_list(const Layout& l) {
    panel(state.m_window, l.m_list);
    for (size_t n = 0; n < state.m_count; ++n) {
        if (net::interface_info(n, shown) != sys::Status::kOk) {
            break;
        }
        const Rect row{l.m_list.m_x + 1, l.m_list.m_y + 1 + static_cast<int32_t>(n) * kRowHeight,
                       l.m_list.m_width - 2, kRowHeight};
        if (row.m_y + row.m_height > l.m_list.m_y + l.m_list.m_height) {
            break;
        }
        if (static_cast<int32_t>(n) == state.m_selected) {
            fill(state.m_window, row, kSelection);
        }
        fill(state.m_window, Rect{row.m_x + 9, row.m_y + 9, 9, 9}, health(shown));
        Line line;
        line.format("%s  %s", field(shown.m_name), condition(shown));
        text(state.m_window, row.m_x + 28, row.m_y + 5, fit(line.view(), row.m_width - 32), kText);
        line.clear();
        if (shown.m_address != 0) {
            line.format("%s/%d", lib::format_ipv4(shown.m_address).view(),
                        lib::mask_prefix(shown.m_netmask));
        } else {
            line.append(field(shown.m_model));
        }
        text(state.m_window, row.m_x + 28, row.m_y + 5 + kLine, fit(line.view(), row.m_width - 32),
             kDim);
    }
    if (state.m_count <= 1) {
        const int32_t y = l.m_list.m_y + l.m_list.m_height - 2 * kLine - 4;
        text(state.m_window, l.m_list.m_x + 10, y, "No supported network", kAmber);
        text(state.m_window, l.m_list.m_x + 10, y + kLine, "card found.", kAmber);
    }
}

// Rows of a panel from its top; those beyond its end are not drawn.
class Rows {
public:
    Rows(const Rect& area, size_t skip) : m_area(area), m_skip(skip), m_limit(rows_of(area)) {}

    void add(lib::StringView line, Color color) {
        const size_t row = m_row++;
        if (row >= m_skip && row - m_skip < m_limit) {
            text(state.m_window, m_area.m_x + 10, y_of(row), fit(line, m_area.m_width - 20), color);
        }
    }

    void pair(lib::StringView label, lib::StringView value, Color color = kText) {
        const size_t row = m_row++;
        if (row >= m_skip && row - m_skip < m_limit) {
            const int32_t x = m_area.m_x + 10;
            const int32_t value_x = x + kLabelColumns * kGlyphWidth;
            text(state.m_window, x, y_of(row), label, kDim);
            text(state.m_window, value_x, y_of(row),
                 fit(value, m_area.m_x + m_area.m_width - 10 - value_x), color);
        }
    }

    [[nodiscard]] size_t count() const { return m_row; }

private:
    [[nodiscard]] int32_t y_of(size_t row) const {
        return m_area.m_y + 6 + static_cast<int32_t>(row - m_skip) * kLine;
    }

    Rect m_area;
    size_t m_skip;
    size_t m_limit;
    size_t m_row = 0;
};

void draw_interface(Rows& rows) {
    if (!load_selected()) {
        rows.add("No interface.", kDim);
        return;
    }
    const net::Interface& i = shown;
    Line line;
    line.format("%s, %s", field(i.m_name), field(i.m_model));
    rows.pair("Interface", line.view());
    line.clear();
    line.append(condition(i));
    if (i.m_link && i.m_speed_mbps != 0) {
        line.append_format(", link %u Mb/s", i.m_speed_mbps);
    }
    line.append_format(", MTU %u", i.m_mtu);
    rows.pair("Status", line.view(), health(i));
    rows.pair("MAC", i.m_loopback ? lib::StringView{"none"} : lib::format_mac(i.m_mac).view());
    const auto address = [&rows](lib::StringView label, uint32_t value) {
        rows.pair(label, value != 0 ? lib::format_ipv4(value).view() : lib::StringView{"none"},
                  value != 0 ? kText : kDim);
    };
    address("IPv4", i.m_address);
    address("Netmask", i.m_netmask);
    address("Gateway", i.m_gateway);
    address("DNS server", i.m_dns);
    line.clear();
    line.append(field(i.m_method));
    if (i.m_uses_dhcp) {
        line.append_format(", %s", field(i.m_dhcp));
    }
    rows.pair("Configured", line.view());
    line.clear();
    if (i.m_leased) {
        line.format("%u s, %u s left", i.m_lease_s, i.m_lease_left_s);
        rows.pair("Lease", line.view());
    } else {
        rows.pair("Lease", "none", kDim);
    }
    line.clear();
    line.format("%u packets, %u bytes, %u dropped", i.m_rx_packets, i.m_rx_bytes, i.m_rx_dropped);
    rows.pair("Received", line.view());
    line.clear();
    line.format("%u packets, %u bytes, %u dropped", i.m_tx_packets, i.m_tx_bytes, i.m_tx_dropped);
    rows.pair("Sent", line.view());
    if (!i.m_loopback) {
        line.clear();
        line.format("%u errors, %u missed, %u interrupts", i.m_device_errors, i.m_device_missed,
                    i.m_interrupts);
        rows.pair("Card", line.view());
    }
}

void draw_caches(Rows& rows) {
    Line line;
    rows.add("ARP: IPv4 to Ethernet addresses", kAccentHover);
    net::ArpEntry a;
    size_t n = 0;
    for (; net::arp_entry(n, a) == sys::Status::kOk; ++n) {
        line.clear();
        line.format("%-16s %-18s %-6s", lib::format_ipv4(a.m_address).view(),
                    a.m_resolved ? lib::format_mac(a.m_mac).view() : lib::StringView{"(asking)"},
                    field(a.m_interface));
        if (a.m_resolved) {
            line.append_format(" %u s left", a.m_expires_s);
        }
        rows.add(line.view(), a.m_resolved ? kText : kAmber);
    }
    if (n == 0) {
        rows.add("empty", kDim);
    }
    rows.add("", kDim);
    rows.add("DNS: names looked up", kAccentHover);
    net::DnsEntry d;
    for (n = 0; net::dns_entry(n, d) == sys::Status::kOk; ++n) {
        line.clear();
        line.format("%-34s %-16s %u s left", field(d.m_name),
                    d.m_negative ? lib::StringView{"no such name"}
                                 : lib::format_ipv4(d.m_address).view(),
                    d.m_expires_s);
        rows.add(line.view(), d.m_negative ? kAmber : kText);
    }
    if (n == 0) {
        rows.add("empty", kDim);
    }
}

void append_endpoint(Line& line, uint32_t address, uint16_t port) {
    lib::FixedString<24> end;
    end.append(address != 0 ? lib::format_ipv4(address).view() : lib::StringView{"*"});
    if (port != 0) {
        end.append_format(":%u", port);
    }
    line.append_format("%-22s ", end.view());
}

void draw_sockets(Rows& rows) {
    rows.add("Type  Local                  Remote                 State        PID", kDim);
    net::SocketEntry s;
    size_t n = 0;
    for (; net::socket_entry(n, s) == sys::Status::kOk; ++n) {
        Line line;
        line.format("%-5s ", field(s.m_type));
        append_endpoint(line, s.m_local_address, s.m_local_port);
        append_endpoint(line, s.m_remote_address, s.m_remote_port);
        line.append_format("%-12s %u", field(s.m_state), s.m_process);
        rows.add(line.view(), kText);
    }
    if (n == 0) {
        rows.add("No open sockets.", kDim);
    }
}

void draw_counters(Rows& rows) {
    net::Counter c;
    for (size_t n = 0; net::counter(n, c) == sys::Status::kOk; ++n) {
        Line line;
        line.format("%-30s %u", field(c.m_name), c.m_value);
        rows.add(line.view(), c.m_value != 0 ? kText : kDim);
    }
}

[[nodiscard]] size_t draw_page(const Rect& area, size_t skip) {
    panel(state.m_window, area);
    Rows rows{area, skip};
    switch (state.m_tab) {
    case kCaches:
        draw_caches(rows);
        break;
    case kSockets:
        draw_sockets(rows);
        break;
    case kCounters:
        draw_counters(rows);
        break;
    default:
        draw_interface(rows);
        break;
    }
    return rows.count();
}

[[nodiscard]] Color line_color(net::LineKind kind) {
    switch (kind) {
    case net::LineKind::kGood:
        return kGood;
    case net::LineKind::kBad:
        return kError;
    case net::LineKind::kDim:
        return kDim;
    case net::LineKind::kPlain:
        break;
    }
    return kText;
}

void draw_tools(const Layout& l) {
    text(state.m_window, kMargin, l.m_host.m_y + (kButtonHeight - kGlyphHeight) / 2, "Host:",
         kDim);
    fill(state.m_window, l.m_host, kPanel);
    frame(state.m_window, l.m_host, kAccent);
    // The end of a long name, where the typing happens, and the cursor.
    const auto columns = static_cast<size_t>((l.m_host.m_width - 14) / kGlyphWidth);
    lib::StringView host = state.m_host.view();
    if (host.size() > columns) {
        host = host.substr(host.size() - columns, columns);
    }
    const int32_t y = l.m_host.m_y + (kButtonHeight - kGlyphHeight) / 2;
    text(state.m_window, l.m_host.m_x + 6, y, host, kText);
    fill(state.m_window, Rect{l.m_host.m_x + 6 + text_width(host), y, 2, kGlyphHeight}, kAccent);
    const bool busy = net::probe_running();
    for (int32_t i = 0; i < 4; ++i) {
        draw_button(state.m_window, state.m_tools[i], state.m_hot_tool == i,
                    busy ? i == kStop : i == kPing);
    }
    panel(state.m_window, l.m_results);
    net::ProbeLine line;
    size_t n = 0;
    Rows rows{l.m_results, 0};
    for (; net::probe_line(n, line) == sys::Status::kOk; ++n) {
        rows.add(field(line.m_text), line_color(line.m_kind));
    }
    if (busy) {
        rows.add("...", kDim);
    } else if (n == 0) {
        rows.add("Type a host name or an address, then Ping, Look up or Diagnose.", kDim);
    }
}

void redraw() {
    const Layout l = layout();
    if (l.m_width == 0) {
        return;
    }
    count_interfaces();
    if (state.m_selected >= static_cast<int32_t>(state.m_count)) {
        state.m_selected = 0;
    }
    fill(state.m_window, Rect{0, 0, l.m_width, l.m_height}, kBackground);
    const bool have = load_selected();
    state.m_bar[kSwitch].m_label = have && !shown.m_up ? "Switch on" : "Switch off";
    static_cast<void>(lay_out_buttons(state.m_bar, kMargin, kMargin));
    for (int32_t i = 0; i < 2; ++i) {
        draw_button(state.m_window, state.m_bar[i], state.m_hot_bar == i);
    }
    draw_list(l);
    for (int32_t i = 0; i < kTabCount; ++i) {
        draw_button(state.m_window, state.m_tabs[i], state.m_hot_tab == i, state.m_tab == i);
    }
    const size_t rows = draw_page(l.m_details, state.m_scroll);
    const size_t visible = rows_of(l.m_details);
    const size_t limit = rows > visible ? rows - visible : 0;
    if (state.m_scroll > limit) {
        state.m_scroll = limit;  // the table became shorter, or was scrolled past its end
        static_cast<void>(draw_page(l.m_details, state.m_scroll));
    }
    draw_tools(l);
    text(state.m_window, kMargin, l.m_status_y,
         fit(state.m_message.view(), l.m_width - 2 * kMargin),
         state.m_message_error ? kError : kDim);
    drawn(sys::gui::present(state.m_window));
}

// ---- Actions ----------------------------------------------------------------------------------

void act_bar(int32_t button) {
    if (!load_selected()) {
        return;
    }
    lib::FixedString<96> line;
    sys::Status status = sys::Status::kOk;
    if (button == kRenew) {
        status = net::start_dhcp(field(shown.m_name));
        line.format("%s: asking DHCP for an address", field(shown.m_name));
    } else {
        const bool up = !shown.m_up;
        status = net::set_up(field(shown.m_name), up);
        line.format("%s: switched %s", field(shown.m_name), up ? "on" : "off");
    }
    if (status != sys::Status::kOk) {
        line.clear();
        line.format("%s: %s", field(shown.m_name), sys::status_name(status));
    }
    set_message(status != sys::Status::kOk, line.view());
}

void act_tool(int32_t button) {
    if (button == kStop) {
        net::stop_probe();
        return;
    }
    if (button != kDiagnose && state.m_host.empty()) {
        set_message(true, "Type a host name or an address first.");
        return;
    }
    const sys::Status status =
        net::start_probe(button == kPing     ? net::ProbeKind::kPing
                         : button == kLookup ? net::ProbeKind::kLookup
                                             : net::ProbeKind::kDiagnose,
                         state.m_host.view());
    if (status == sys::Status::kBusy) {
        set_message(true, "A tool is still running; Stop ends it.");
    } else if (status != sys::Status::kOk) {
        set_message(true, sys::status_name(status));
    } else {
        set_message(false, button == kPing     ? "Pinging."
                           : button == kLookup ? "Looking the name up."
                                               : "Checking the network step by step.");
    }
}

void show_tab(int32_t tab) {
    state.m_tab = (tab + kTabCount) % kTabCount;
    state.m_scroll = 0;
}

void select(int32_t index) {
    if (index >= 0 && index < static_cast<int32_t>(state.m_count)) {
        state.m_selected = index;
    }
}

void scroll_by(int32_t rows) {
    const int32_t next = static_cast<int32_t>(state.m_scroll) + rows;
    state.m_scroll = next > 0 ? static_cast<size_t>(next) : 0;  // redraw() keeps the end
}

[[nodiscard]] bool handle_key(const sys::gui::Event& event) {
    switch (event.m_key) {
    case sys::gui::Key::kUp:
        select(state.m_selected - 1);
        return true;
    case sys::gui::Key::kDown:
        select(state.m_selected + 1);
        return true;
    case sys::gui::Key::kPageUp:
        scroll_by(-5);
        return true;
    case sys::gui::Key::kPageDown:
        scroll_by(5);
        return true;
    case sys::gui::Key::kTab:
        show_tab(state.m_tab + 1);
        return true;
    case sys::gui::Key::kEnter:
    case sys::gui::Key::kF2:
        act_tool(kPing);
        return true;
    case sys::gui::Key::kF3:
        act_tool(kLookup);
        return true;
    case sys::gui::Key::kF4:
        act_tool(kDiagnose);
        return true;
    case sys::gui::Key::kF5:
        act_bar(kRenew);
        return true;
    case sys::gui::Key::kF6:
        act_bar(kSwitch);
        return true;
    default:
        return state.m_host.key(event);
    }
}

void handle_click(const sys::gui::Event& event) {
    if (const int32_t bar = button_at(state.m_bar, event.m_x, event.m_y); bar >= 0) {
        act_bar(bar);
    } else if (const int32_t tab = button_at(state.m_tabs, event.m_x, event.m_y); tab >= 0) {
        show_tab(tab);
    } else if (const int32_t tool = button_at(state.m_tools, event.m_x, event.m_y); tool >= 0) {
        act_tool(tool);
    } else if (const Layout l = layout(); inside(l.m_list, event.m_x, event.m_y)) {
        select((event.m_y - l.m_list.m_y - 1) / kRowHeight);
    }
}

// True when the window was closed.
[[nodiscard]] bool handle(const sys::gui::Event& event, bool& dirty) {
    switch (event.m_type) {
    case sys::gui::EventType::kClose:
        return true;
    case sys::gui::EventType::kResize:
        dirty = true;
        break;
    case sys::gui::EventType::kKey:
        if (event.m_pressed && event.m_key == sys::gui::Key::kEscape) {
            return true;
        }
        dirty = (event.m_pressed && handle_key(event)) || dirty;
        break;
    case sys::gui::EventType::kMouseMove: {
        const int32_t bar = button_at(state.m_bar, event.m_x, event.m_y);
        const int32_t tab = button_at(state.m_tabs, event.m_x, event.m_y);
        const int32_t tool = button_at(state.m_tools, event.m_x, event.m_y);
        dirty = dirty || bar != state.m_hot_bar || tab != state.m_hot_tab ||
                tool != state.m_hot_tool;
        state.m_hot_bar = bar;
        state.m_hot_tab = tab;
        state.m_hot_tool = tool;
        break;
    }
    case sys::gui::EventType::kMouseDown:
        if (event.m_button == sys::gui::kButtonLeft) {
            handle_click(event);
            dirty = true;
        }
        break;
    case sys::gui::EventType::kMouseWheel:
        scroll_by(event.m_wheel > 0 ? 3 : -3);
        dirty = true;
        break;
    default:
        break;
    }
    return false;
}

void run_window() {
    count_interfaces();
    state.m_selected = state.m_count > 1 ? 1 : 0;  // the first card, if there is one
    set_message(false, "Enter pings, F3 looks up, F4 diagnoses, F5 renews DHCP, F6 switches the "
                       "interface, Tab the page.");
    redraw();
    uint64_t next = sys::uptime_ms() + kRefreshMs;
    bool was_busy = false;
    for (;;) {
        sys::gui::Event event;
        sys::Status status = sys::Status::kOk;
        bool dirty = false;
        while ((status = sys::gui::poll_event(state.m_window, event)) == sys::Status::kOk) {
            if (handle(event, dirty)) {
                drawn(sys::gui::destroy_window(state.m_window));
                return;
            }
        }
        if (status == sys::Status::kBadHandle) {
            return;  // the window is gone
        }
        const bool busy = net::probe_running();
        if (was_busy && !busy) {
            set_message(false, "Done.");
            dirty = true;
        }
        was_busy = busy;
        if (sys::uptime_ms() >= next || dirty) {
            redraw();
            next = sys::uptime_ms() + (busy ? kProbeRefreshMs : kRefreshMs);
        }
        sys::sleep_ms(kPollMs);
    }
}

}  // namespace

void main(void*) {
    if (__atomic_exchange_n(&running, true, __ATOMIC_ACQ_REL)) {
        return;  // one window at a time
    }
    // Fresh state, field by field: a State temporary would not fit the stack rule.
    state.m_tab = kInterface;
    state.m_scroll = 0;
    state.m_hot_bar = -1;
    state.m_hot_tab = -1;
    state.m_hot_tool = -1;
    state.m_host.clear();
    sys::gui::WindowSpec spec;
    sys::copy_string("Network Manager", spec.m_title);
    spec.m_width = 860;
    spec.m_height = 604;
    spec.m_flags = sys::gui::kClosable | sys::gui::kMinimizable | sys::gui::kResizable;
    spec.m_background = kBackground;
    spec.m_icon = sys::gui::Icon::kNetwork;
    if (sys::gui::create_window(spec, state.m_window) == sys::Status::kOk) {
        run_window();
        net::stop_probe();
        while (net::probe_running()) {
            sys::sleep_ms(kPollMs);  // its thread uses this process's sockets
        }
    }
    __atomic_store_n(&running, false, __ATOMIC_RELEASE);
}

}  // namespace valk::netmgr
