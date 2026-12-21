// The Device Manager (ROADMAP 10.10, include/hardware/hardware.hpp): the device
// tree on the left, the selected device on the right, a toolbar with Refresh,
// Detach and Attach, a status line. Refreshed once a second, so that the
// interrupt counters move.

#include "hardware/hardware.hpp"

#include <stddef.h>
#include <stdint.h>

#include "apps/ui.hpp"
#include "lib/fixed_string.hpp"
#include "lib/string_view.hpp"
#include "sys/gui.hpp"
#include "sys/hardware.hpp"
#include "sys/process.hpp"
#include "sys/system.hpp"
#include "sys/types.hpp"

namespace valk::hardware {

namespace {

using namespace apps::ui;

constexpr size_t kMaxDevices = 128;
constexpr uint64_t kRefreshMs = 1000;
constexpr uint64_t kPollMs = 50;
constexpr int32_t kIndent = 14;
constexpr int32_t kLabelColumns = 11;
constexpr Color kAmber = rgb(0xF5, 0xB7, 0x4A);

enum ButtonIndex : int32_t { kRefresh = 0, kDetach = 1, kAttach = 2 };

struct State {
    Window m_window = sys::gui::kNoWindow;
    // The tree in display order: depth first, children in id order.
    uint32_t m_ids[kMaxDevices] = {};
    uint8_t m_depth[kMaxDevices] = {};
    size_t m_count = 0;
    int32_t m_selected = -1;
    size_t m_scroll = 0;
    Button m_buttons[3] = {{{}, "Refresh"}, {{}, "Detach"}, {{}, "Attach"}};
    int32_t m_hot = -1;
    lib::FixedString<96> m_message;
    bool m_message_error = false;
};

constinit State state;
constinit bool running = false;
// The registry's shape, for building the order.
constinit uint32_t all_ids[kMaxDevices] = {};
constinit uint32_t all_parents[kMaxDevices] = {};
constinit uint32_t walk_ids[kMaxDevices] = {};
constinit uint8_t walk_depth[kMaxDevices] = {};

template <size_t N>
[[nodiscard]] constexpr lib::StringView field(const char (&chars)[N]) {
    return view_of(chars, N);
}

[[nodiscard]] Color state_color(sys::DeviceState s) {
    switch (s) {
    case sys::DeviceState::kBound:
        return kGood;
    case sys::DeviceState::kNoDriver:
        return kAmber;
    case sys::DeviceState::kDetached:
        return kAccentHover;
    case sys::DeviceState::kUnused:
        return kDim;
    case sys::DeviceState::kUnsupported:
    case sys::DeviceState::kFailed:
    case sys::DeviceState::kAbsent:
        return kError;
    }
    return kDim;
}

// Rebuilds the display order from the registry; keeps the selection on the
// same device.
void load() {
    const uint32_t selected_id =
        state.m_selected >= 0 ? state.m_ids[state.m_selected] : 0;  // no device has id 0
    size_t n = 0;
    sys::DeviceInfo d;
    while (n < kMaxDevices && sys::device_info(n, d) == sys::Status::kOk) {
        all_ids[n] = d.m_id;
        all_parents[n] = d.m_parent;
        ++n;
    }
    size_t top = 0;
    for (size_t i = n; i-- > 0;) {
        if (all_parents[i] == 0) {
            walk_ids[top] = all_ids[i];
            walk_depth[top] = 0;
            ++top;
        }
    }
    state.m_count = 0;
    while (top > 0 && state.m_count < kMaxDevices) {
        --top;
        const uint32_t id = walk_ids[top];
        const uint8_t depth = walk_depth[top];
        state.m_ids[state.m_count] = id;
        state.m_depth[state.m_count] = depth;
        ++state.m_count;
        for (size_t i = n; i-- > 0;) {
            if (all_parents[i] == id && top < kMaxDevices) {
                walk_ids[top] = all_ids[i];
                walk_depth[top] = static_cast<uint8_t>(depth + 1);
                ++top;
            }
        }
    }
    state.m_selected = state.m_count > 0 ? 0 : -1;
    for (size_t i = 0; i < state.m_count; ++i) {
        if (state.m_ids[i] == selected_id) {
            state.m_selected = static_cast<int32_t>(i);
        }
    }
}

[[nodiscard]] bool selected_device(sys::DeviceInfo& out) {
    return state.m_selected >= 0 &&
           sys::device_by_id(state.m_ids[state.m_selected], out) == sys::Status::kOk;
}

// ---- Layout --------------------------------------------------------------------------------

struct Layout {
    Rect m_list;
    Rect m_details;
    int32_t m_toolbar_end = 0;
    int32_t m_status_y = 0;
};

[[nodiscard]] Layout layout() {
    int32_t width = 0;
    int32_t height = 0;
    drawn(sys::gui::client_size(state.m_window, width, height));
    Layout l;
    l.m_toolbar_end = lay_out_buttons(state.m_buttons, kMargin, kMargin);
    const int32_t top = kMargin + kButtonHeight + 8;
    l.m_status_y = height - kMargin - kGlyphHeight;
    const int32_t panel_height = l.m_status_y - 8 - top;
    const int32_t list_width = (width - 3 * kMargin) * 9 / 20;
    l.m_list = Rect{kMargin, top, list_width, panel_height};
    l.m_details = Rect{2 * kMargin + list_width, top, width - 3 * kMargin - list_width,
                       panel_height};
    return l;
}

[[nodiscard]] size_t visible_rows(const Layout& l) {
    const int32_t rows = (l.m_list.m_height - 4) / kLine;
    return rows > 0 ? static_cast<size_t>(rows) : 1;
}

void keep_selection_visible(const Layout& l) {
    if (state.m_selected < 0) {
        return;
    }
    const auto selected = static_cast<size_t>(state.m_selected);
    if (selected < state.m_scroll) {
        state.m_scroll = selected;
    } else if (selected >= state.m_scroll + visible_rows(l)) {
        state.m_scroll = selected + 1 - visible_rows(l);
    }
}

// ---- Drawing -------------------------------------------------------------------------------

void draw_toolbar(const Layout& l, const sys::DeviceInfo* selected) {
    const bool enabled[3] = {true, selected != nullptr && selected->m_can_detach,
                             selected != nullptr && selected->m_can_attach};
    for (int32_t i = 0; i < 3; ++i) {
        const Button& b = state.m_buttons[i];
        if (enabled[i]) {
            draw_button(state.m_window, b, state.m_hot == i, i == kRefresh);
        } else {
            fill(state.m_window, b.m_rect, kPanel);
            frame(state.m_window, b.m_rect, kPanelEdge);
            text(state.m_window, b.m_rect.m_x + 10,
                 b.m_rect.m_y + (b.m_rect.m_height - kGlyphHeight) / 2, b.m_label, kDim);
        }
    }
    sys::HardwareSummary h;
    if (sys::hardware_summary(h) != sys::Status::kOk) {
        return;
    }
    lib::FixedString<96> line;
    line.format("%u devices: %u bound, %u without a driver; MSI %u of %u vectors, %u interrupts",
                h.m_devices, h.m_bound, h.m_no_driver, h.m_msi_vectors_used,
                h.m_msi_vectors_total, h.m_msi_interrupts);
    int32_t width = 0;
    int32_t height = 0;
    drawn(sys::gui::client_size(state.m_window, width, height));
    const int32_t x = l.m_toolbar_end + 10;
    text(state.m_window, x, kMargin + (kButtonHeight - kGlyphHeight) / 2,
         fit(line.view(), width - kMargin - x), kDim);
}

void draw_list(const Layout& l) {
    panel(state.m_window, l.m_list);
    const size_t rows = visible_rows(l);
    for (size_t row = 0; row < rows && state.m_scroll + row < state.m_count; ++row) {
        const size_t index = state.m_scroll + row;
        sys::DeviceInfo d;
        if (sys::device_by_id(state.m_ids[index], d) != sys::Status::kOk) {
            continue;
        }
        const int32_t y = l.m_list.m_y + 2 + static_cast<int32_t>(row) * kLine;
        const Rect line{l.m_list.m_x + 2, y, l.m_list.m_width - 4, kLine};
        if (static_cast<int32_t>(index) == state.m_selected) {
            fill(state.m_window, line, kSelection);
        }
        const int32_t x = l.m_list.m_x + 8 + state.m_depth[index] * kIndent;
        fill(state.m_window, Rect{x, y + 6, 8, 8}, state_color(d.m_state));
        lib::FixedString<96> label;
        label.format("%s  %s", field(d.m_name), field(d.m_description));
        const int32_t room = l.m_list.m_x + l.m_list.m_width - 6 - x - 14;
        text(state.m_window, x + 14, y + 2, fit(label.view(), room),
             d.m_state == sys::DeviceState::kUnused ? kDim : kText);
    }
}

// Rows of "label   value" down the details panel.
class Details {
public:
    Details(Window window, const Rect& area) : m_window(window), m_area(area), m_y(area.m_y + 8) {}

    void heading(lib::StringView title) {
        text(m_window, m_area.m_x + 10, m_y, fit(title, m_area.m_width - 20), kAccentHover);
        m_y += kLine + 2;
    }

    void row(lib::StringView label, lib::StringView value, Color color = kText) {
        if (m_y + kLine > m_area.m_y + m_area.m_height) {
            return;
        }
        text(m_window, m_area.m_x + 10, m_y, label, kDim);
        const int32_t x = m_area.m_x + 10 + kLabelColumns * kGlyphWidth;
        const int32_t width = m_area.m_x + m_area.m_width - 10 - x;
        // Long values continue on the next row.
        lib::StringView rest = value;
        do {
            const lib::StringView part = fit(rest, width);
            text(m_window, x, m_y, part, color);
            rest = rest.substr(part.size(), rest.size() - part.size());
            m_y += kLine;
        } while (!rest.empty() && m_y + kLine <= m_area.m_y + m_area.m_height);
    }

private:
    Window m_window;
    Rect m_area;
    int32_t m_y;
};

void draw_details(const Layout& l, const sys::DeviceInfo* d) {
    panel(state.m_window, l.m_details);
    if (d == nullptr) {
        text(state.m_window, l.m_details.m_x + 10, l.m_details.m_y + 8, "No device selected.",
             kDim);
        return;
    }
    Details out{state.m_window, l.m_details};
    lib::FixedString<96> value;
    value.format("%s (device %u)", field(d->m_name), d->m_id);
    out.heading(value.view());
    out.row("Device", field(d->m_description));
    value.format("%s, on the %s bus", sys::device_class_name(d->m_class),
                 sys::device_bus_name(d->m_bus));
    out.row("Class", value.view());
    out.row("State", sys::device_state_name(d->m_state), state_color(d->m_state));
    out.row("Driver", d->m_driver[0] != '\0' ? field(d->m_driver) : lib::StringView{"none"});
    if (d->m_status[0] != '\0') {
        out.row("Status", field(d->m_status));
    }
    if (d->m_bus == sys::DeviceBus::kPci) {
        value.format("%02X:%02X.%u  [%04X:%04X]", d->m_pci_bus, d->m_pci_device,
                     d->m_pci_function, d->m_vendor, d->m_device);
        out.row("PCI", value.view());
        value.format("%02X:%02X:%02X, revision %02X", d->m_class_code, d->m_subclass,
                     d->m_prog_if, d->m_revision);
        out.row("Class code", value.view());
    }
    if (d->m_interrupt_mode != sys::InterruptMode::kNone) {
        if (d->m_irq < 16) {
            value.format("%s, IRQ %u, vector 0x%02X", sys::interrupt_mode_name(d->m_interrupt_mode),
                         d->m_irq, d->m_vector);
        } else {
            value.format("%s, vector 0x%02X", sys::interrupt_mode_name(d->m_interrupt_mode),
                         d->m_vector);
        }
        out.row("Interrupt", value.view());
        value.format("%u", d->m_interrupts);
        out.row("Received", value.view(), kGood);
    }
    for (uint8_t i = 0; i < d->m_resource_count && i < sys::kMaxDeviceResources; ++i) {
        const sys::DeviceResource& r = d->m_resources[i];
        switch (r.m_kind) {
        case sys::ResourceKind::kIoPorts:
            value.format("I/O 0x%X-0x%X", r.m_start, r.m_start + r.m_size - 1);
            break;
        case sys::ResourceKind::kMemory:
            if ((r.m_size & ((1u << 20) - 1)) == 0) {
                value.format("memory 0x%X, %u MiB", r.m_start, r.m_size >> 20);
            } else if ((r.m_size & 1023) == 0) {
                value.format("memory 0x%X, %u KiB", r.m_start, r.m_size >> 10);
            } else {
                value.format("memory 0x%X, %u bytes", r.m_start, r.m_size);
            }
            break;
        case sys::ResourceKind::kIrq:
            value.format("IRQ %u", r.m_start);
            break;
        case sys::ResourceKind::kMsiVector:
            value.format("MSI vector 0x%X", r.m_start);
            break;
        case sys::ResourceKind::kBusRange:
            value.format("buses %02X-%02X", r.m_start, r.m_start + r.m_size - 1);
            break;
        case sys::ResourceKind::kNone:
            continue;
        }
        out.row(i == 0 ? lib::StringView{"Resources"} : lib::StringView{""}, value.view());
    }
    sys::DeviceInfo parent;
    if (d->m_parent != 0 && sys::device_by_id(d->m_parent, parent) == sys::Status::kOk) {
        value.format("%s (device %u)", field(parent.m_name), parent.m_id);
        out.row("Parent", value.view());
    }
}

void redraw() {
    int32_t width = 0;
    int32_t height = 0;
    if (sys::gui::client_size(state.m_window, width, height) != sys::Status::kOk) {
        return;
    }
    fill(state.m_window, Rect{0, 0, width, height}, kBackground);
    const Layout l = layout();
    keep_selection_visible(l);
    sys::DeviceInfo selected;
    const bool has_selection = selected_device(selected);
    draw_toolbar(l, has_selection ? &selected : nullptr);
    draw_list(l);
    draw_details(l, has_selection ? &selected : nullptr);
    text(state.m_window, kMargin, l.m_status_y,
         fit(state.m_message.view(), width - 2 * kMargin),
         state.m_message_error ? kError : kDim);
    drawn(sys::gui::present(state.m_window));
}

// ---- Actions -------------------------------------------------------------------------------

void set_message(bool error, lib::StringView message) {
    state.m_message.clear();
    state.m_message.append(message);
    state.m_message_error = error;
}

void act(int32_t button) {
    if (button == kRefresh) {
        load();
        set_message(false, "Refreshed.");
        return;
    }
    sys::DeviceInfo d;
    if (!selected_device(d)) {
        return;
    }
    const bool detach = button == kDetach;
    if ((detach && !d.m_can_detach) || (!detach && !d.m_can_attach)) {
        set_message(true, detach ? "Its driver cannot let go of this device."
                                 : "No driver can take this device now.");
        return;
    }
    const sys::Status status = detach ? sys::device_detach(d.m_id) : sys::device_attach(d.m_id);
    sys::DeviceInfo after;
    const bool known = sys::device_by_id(d.m_id, after) == sys::Status::kOk;
    lib::FixedString<96> line;
    if (status == sys::Status::kOk) {
        line.format("%s %s: %s", field(d.m_name), detach ? "detached" : "attached",
                    known ? field(after.m_status) : lib::StringView{});
        set_message(false, line.view());
    } else {
        line.format("%s: %s; %s", field(d.m_name), sys::status_name(status),
                    known ? field(after.m_status) : lib::StringView{});
        set_message(true, line.view());
    }
}

void move_selection(int32_t delta) {
    if (state.m_count == 0) {
        return;
    }
    int32_t next = state.m_selected + delta;
    const auto last = static_cast<int32_t>(state.m_count) - 1;
    next = next < 0 ? 0 : next > last ? last : next;
    state.m_selected = next;
}

[[nodiscard]] bool handle_key(const sys::gui::Event& event) {
    const auto page = static_cast<int32_t>(visible_rows(layout()));
    switch (event.m_key) {
    case sys::gui::Key::kUp:
        move_selection(-1);
        return true;
    case sys::gui::Key::kDown:
        move_selection(1);
        return true;
    case sys::gui::Key::kPageUp:
        move_selection(-page);
        return true;
    case sys::gui::Key::kPageDown:
        move_selection(page);
        return true;
    case sys::gui::Key::kHome:
        move_selection(-static_cast<int32_t>(state.m_count));
        return true;
    case sys::gui::Key::kEnd:
        move_selection(static_cast<int32_t>(state.m_count));
        return true;
    case sys::gui::Key::kF5:
        act(kRefresh);
        return true;
    case sys::gui::Key::kDelete:  // the Detach button's key
        act(kDetach);
        return true;
    case sys::gui::Key::kInsert:  // the Attach button's key
        act(kAttach);
        return true;
    default:
        return false;
    }
}

[[nodiscard]] int32_t row_at(int32_t x, int32_t y) {
    const Layout l = layout();
    if (!inside(l.m_list, x, y)) {
        return -1;
    }
    const int32_t row = (y - l.m_list.m_y - 2) / kLine;
    const size_t index = state.m_scroll + static_cast<size_t>(row < 0 ? 0 : row);
    return index < state.m_count ? static_cast<int32_t>(index) : -1;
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
        dirty = event.m_pressed && handle_key(event);
        break;
    case sys::gui::EventType::kMouseMove: {
        const int32_t hot = button_at(state.m_buttons, event.m_x, event.m_y);
        dirty = hot != state.m_hot;
        state.m_hot = hot;
        break;
    }
    case sys::gui::EventType::kMouseDown: {
        if (event.m_button != sys::gui::kButtonLeft) {
            break;
        }
        const int32_t button = button_at(state.m_buttons, event.m_x, event.m_y);
        if (button >= 0) {
            act(button);
            dirty = true;
            break;
        }
        const int32_t row = row_at(event.m_x, event.m_y);
        if (row >= 0) {
            state.m_selected = row;
            dirty = true;
        }
        break;
    }
    case sys::gui::EventType::kMouseWheel: {
        const Layout l = layout();
        const int32_t limit =
            static_cast<int32_t>(state.m_count) - static_cast<int32_t>(visible_rows(l));
        int32_t scroll = static_cast<int32_t>(state.m_scroll) + (event.m_wheel > 0 ? 3 : -3);
        scroll = scroll > limit ? limit : scroll;
        scroll = scroll < 0 ? 0 : scroll;
        state.m_scroll = static_cast<size_t>(scroll);
        if (state.m_selected >= 0 &&
            (static_cast<size_t>(state.m_selected) < state.m_scroll ||
             static_cast<size_t>(state.m_selected) >= state.m_scroll + visible_rows(l))) {
            state.m_selected = static_cast<int32_t>(state.m_scroll);
        }
        dirty = true;
        break;
    }
    case sys::gui::EventType::kFocusOut:
        dirty = state.m_hot >= 0;
        state.m_hot = -1;
        break;
    default:
        break;
    }
    return false;
}

void run_window() {
    load();
    set_message(false,
                "Up/Down select, F5 refreshes, Del detaches, Ins attaches the selected device.");
    redraw();
    uint64_t next = sys::uptime_ms() + kRefreshMs;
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
        if (sys::uptime_ms() >= next) {
            next = sys::uptime_ms() + kRefreshMs;
            dirty = true;
        }
        if (dirty) {
            redraw();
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
    state.m_count = 0;
    state.m_selected = -1;
    state.m_scroll = 0;
    state.m_hot = -1;
    state.m_message.clear();
    state.m_message_error = false;
    sys::gui::WindowSpec spec;
    sys::copy_string("Device Manager", spec.m_title);
    spec.m_width = 880;
    spec.m_height = 520;
    spec.m_flags = sys::gui::kClosable | sys::gui::kMinimizable | sys::gui::kResizable;
    spec.m_background = kBackground;
    spec.m_icon = sys::gui::Icon::kHardware;
    if (sys::gui::create_window(spec, state.m_window) == sys::Status::kOk) {
        run_window();
    }
    __atomic_store_n(&running, false, __ATOMIC_RELEASE);
}

}  // namespace valk::hardware
