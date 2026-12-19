// Applications (ROADMAP 9.8, include/applications/applications.hpp).
//
// The list is read from the services each time it is drawn: the desktop
// applications (sys::program_info()) first, then the entries of /bin. Click
// selects, double click or Enter starts; typed characters go into the
// arguments field. The window polls for the end of the programs it started,
// since it is their parent and only it can collect them.

#include "applications/applications.hpp"

#include <stddef.h>
#include <stdint.h>

#include "apps/ui.hpp"
#include "lib/fixed_string.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "sys/fs.hpp"
#include "sys/gui.hpp"
#include "sys/process.hpp"
#include "sys/system.hpp"
#include "sys/types.hpp"

namespace valk::applications {

namespace {

using namespace apps::ui;

constexpr lib::StringView kBin = "/bin";
constexpr int32_t kWidth = 560;
constexpr int32_t kHeight = 440;
constexpr int32_t kRowHeight = 24;
constexpr int32_t kListTop = kMargin + kLine + 4;
constexpr uint64_t kPollMs = 50;
constexpr size_t kMaxArguments = 15;
constexpr size_t kMaxBinEntries = 256;

enum ButtonId : uint8_t { kStart, kRefresh, kButtonCount };

struct Item {
    bool m_valid = false;
    bool m_kernel = false;       // a desktop application, else a /bin program
    char m_name[sys::kMaxName + 1] = {};
    char m_detail[48] = {};
};

struct State {
    Window m_window = sys::gui::kNoWindow;
    size_t m_kernel_count = 0;
    size_t m_count = 0;
    int32_t m_selected = 0;
    size_t m_scroll = 0;
    int32_t m_hot = -1;
    ClickTracker m_clicks;
    LineInput<120> m_arguments;
    lib::FixedString<96> m_message;
    bool m_message_error = false;
    Button m_buttons[kButtonCount] = {{{}, "Start"}, {{}, "Refresh"}};
};

[[nodiscard]] Item item(const State& s, size_t index) {
    Item out;
    if (index < s.m_kernel_count) {
        sys::ProgramInfo info;
        if (sys::program_info(index, info) == sys::Status::kOk) {
            out.m_valid = true;
            out.m_kernel = true;
            sys::copy_string(view_of(info.m_name, sizeof(info.m_name)), out.m_name);
            sys::copy_string(view_of(info.m_description, sizeof(info.m_description)),
                             out.m_detail);
        }
        return out;
    }
    sys::Handle handle = 0;
    if (sys::open(kBin, sys::kOpenRead, handle) != sys::Status::kOk) {
        return out;
    }
    sys::DirEntry entry;
    if (sys::read_dir(handle, index - s.m_kernel_count, entry) == sys::Status::kOk &&
        entry.m_type == sys::FileType::kFile) {
        out.m_valid = true;
        sys::copy_string(view_of(entry.m_name, sizeof(entry.m_name)), out.m_name);
        lib::FixedString<48> detail;
        detail.format("ring-3 program, %u KiB", (entry.m_size + 1023) >> 10);
        sys::copy_string(detail.view(), out.m_detail);
    }
    static_cast<void>(sys::close(handle));
    return out;
}

void refresh(State& s) {
    s.m_kernel_count = 0;
    sys::ProgramInfo info;
    while (sys::program_info(s.m_kernel_count, info) == sys::Status::kOk) {
        ++s.m_kernel_count;
    }
    size_t programs = 0;
    sys::Handle handle = 0;
    if (sys::open(kBin, sys::kOpenRead, handle) == sys::Status::kOk) {
        sys::DirEntry entry;
        while (programs < kMaxBinEntries &&
               sys::read_dir(handle, programs, entry) == sys::Status::kOk) {
            ++programs;
        }
        static_cast<void>(sys::close(handle));
    }
    s.m_count = s.m_kernel_count + programs;
    if (s.m_selected >= static_cast<int32_t>(s.m_count)) {
        s.m_selected = static_cast<int32_t>(s.m_count) - 1;
    }
}

[[nodiscard]] Rect list_rect() {
    return Rect{kMargin, kListTop, kWidth - 2 * kMargin,
                kHeight - kListTop - 3 * kLine - kButtonHeight - 8};
}

[[nodiscard]] size_t visible_rows() {
    return static_cast<size_t>((list_rect().m_height - 4) / kRowHeight);
}

void keep_selection_visible(State& s) {
    if (s.m_selected < 0) {
        return;
    }
    const auto sel = static_cast<size_t>(s.m_selected);
    if (sel < s.m_scroll) {
        s.m_scroll = sel;
    } else if (sel >= s.m_scroll + visible_rows()) {
        s.m_scroll = sel + 1 - visible_rows();
    }
}

void redraw(State& s) {
    const Window w = s.m_window;
    fill(w, Rect{0, 0, kWidth, kHeight}, kBackground);
    lib::FixedString<64> heading;
    heading.format("%u desktop applications, %u programs in /bin", s.m_kernel_count,
                   s.m_count - s.m_kernel_count);
    text(w, kMargin, kMargin, heading.view(), kAccentHover);
    const Rect list = list_rect();
    panel(w, list);
    keep_selection_visible(s);
    for (size_t row = 0; row < visible_rows() && s.m_scroll + row < s.m_count; ++row) {
        const size_t index = s.m_scroll + row;
        const Item it = item(s, index);
        if (!it.m_valid) {
            continue;
        }
        const int32_t y = list.m_y + 2 + static_cast<int32_t>(row) * kRowHeight;
        if (static_cast<int32_t>(index) == s.m_selected) {
            fill(w, Rect{list.m_x + 2, y, list.m_width - 4, kRowHeight}, kSelection);
        }
        drawn(sys::gui::draw_icon(w, it.m_kernel ? sys::gui::Icon::kApplication
                                                 : sys::gui::Icon::kTerminal,
                                  list.m_x + 6, y + 4, 16));
        const lib::StringView name = view_of(it.m_name, sizeof(it.m_name));
        text(w, list.m_x + 28, y + 4, name, it.m_kernel ? kText : kGood);
        const int32_t detail_x = list.m_x + 28 + 14 * kGlyphWidth;
        text(w, detail_x, y + 4,
             fit(view_of(it.m_detail, sizeof(it.m_detail)), list.m_x + list.m_width - detail_x - 6),
             kDim);
    }
    int32_t y = list.m_y + list.m_height + 8;
    const Rect field{kMargin + 11 * kGlyphWidth, y - 3, kWidth - 2 * kMargin - 11 * kGlyphWidth,
                     kGlyphHeight + 6};
    text(w, kMargin, y, "Arguments", kDim);
    panel(w, field);
    lib::FixedString<128> typed;
    typed.format("%s_", s.m_arguments.view());
    text(w, field.m_x + 4, y, fit(typed.view(), field.m_width - 8), kText);
    y += kLine + 6;
    lay_out_buttons(s.m_buttons, kMargin, y);
    for (size_t i = 0; i < kButtonCount; ++i) {
        draw_button(w, s.m_buttons[i], static_cast<int32_t>(i) == s.m_hot, i == kStart);
    }
    text(w, s.m_buttons[kRefresh].m_rect.m_x + s.m_buttons[kRefresh].m_rect.m_width + 12,
         y + 5, "Output appears in the Terminal window.", kDim);
    y += kButtonHeight + 8;
    text(w, kMargin, y, fit(s.m_message.view(), kWidth - 2 * kMargin),
         s.m_message_error ? kError : kText);
    drawn(sys::gui::present(w));
}

void start_selected(State& s) {
    if (s.m_selected < 0) {
        return;
    }
    const Item it = item(s, static_cast<size_t>(s.m_selected));
    if (!it.m_valid) {
        return;
    }
    const lib::StringView name = view_of(it.m_name, sizeof(it.m_name));
    if (it.m_kernel) {
        sys::ThreadId thread = 0;
        const sys::Status status = sys::start_program(name, thread);
        s.m_message_error = status != sys::Status::kOk;
        if (s.m_message_error) {
            s.m_message.format("%s: %s", name, sys::status_name(status));
        } else {
            s.m_message.format("Started %s", name);
        }
        return;
    }
    // The arguments, split at spaces: views into the field's text.
    const lib::StringView typed = s.m_arguments.view();
    lib::StringView arguments[kMaxArguments];
    size_t count = 0;
    for (size_t i = 0; i < typed.size();) {
        while (i < typed.size() && typed[i] == ' ') {
            ++i;
        }
        const size_t start = i;
        while (i < typed.size() && typed[i] != ' ') {
            ++i;
        }
        if (i > start) {
            if (count == kMaxArguments) {
                s.m_message_error = true;
                s.m_message.format("At most %u arguments", kMaxArguments);
                return;
            }
            arguments[count++] = typed.substr(start, i - start);
        }
    }
    char path[sys::kMaxPath + 1] = {};
    lib::FixedString<sys::kMaxPath + 1> full;
    full.format("%s/%s", kBin, name);
    sys::copy_string(full.view(), path);
    sys::ProcessId pid = 0;
    const sys::Status status =
        sys::start_executable(view_of(path, sizeof(path)),
                              lib::Span<const lib::StringView>{arguments, count}, 0, pid);
    s.m_message_error = status != sys::Status::kOk;
    if (s.m_message_error) {
        s.m_message.format("%s: %s", name, sys::status_name(status));
    } else {
        s.m_message.format("Started %s as process %u", name, pid);
    }
}

// Takes the end of every program this window started that has ended.
[[nodiscard]] bool collect(State& s) {
    bool any = false;
    sys::ProcessExit exit;
    while (sys::poll_process(sys::kAnyProcess, exit) == sys::Status::kOk) {
        any = true;
        const lib::StringView name = view_of(exit.m_name, sizeof(exit.m_name));
        s.m_message_error = !(exit.m_reason == sys::ExitReason::kExited && exit.m_code == 0);
        switch (exit.m_reason) {
        case sys::ExitReason::kExited:
            s.m_message.format("[%u] %s exited with code %d", exit.m_pid, name, exit.m_code);
            break;
        case sys::ExitReason::kTerminated:
            s.m_message.format("[%u] %s was terminated, code %d", exit.m_pid, name, exit.m_code);
            break;
        case sys::ExitReason::kFaulted:
            s.m_message.format("[%u] %s crashed: %s", exit.m_pid, name,
                               view_of(exit.m_fault, sizeof(exit.m_fault)));
            break;
        }
    }
    return any;
}

[[nodiscard]] int32_t row_at(const State& s, int32_t x, int32_t y) {
    const Rect list = list_rect();
    if (!inside(list, x, y)) {
        return -1;
    }
    const size_t index = s.m_scroll + static_cast<size_t>((y - list.m_y - 2) / kRowHeight);
    return index < s.m_count ? static_cast<int32_t>(index) : -1;
}

// One event; false once the window is to close.
[[nodiscard]] bool handle(State& s, const sys::gui::Event& event, bool& dirty) {
    using sys::gui::EventType;
    using sys::gui::Key;
    switch (event.m_type) {
    case EventType::kClose:
        return false;
    case EventType::kKey:
        if (!event.m_pressed) {
            break;
        }
        if (event.m_key == Key::kEscape) {
            return false;
        }
        if (event.m_key == Key::kUp || event.m_key == Key::kDown) {
            const int32_t next = s.m_selected + (event.m_key == Key::kUp ? -1 : 1);
            if (next >= 0 && next < static_cast<int32_t>(s.m_count)) {
                s.m_selected = next;
            }
            dirty = true;
        } else if (event.m_key == Key::kEnter) {
            start_selected(s);
            dirty = true;
        } else {
            dirty = s.m_arguments.key(event);
        }
        break;
    case EventType::kMouseMove: {
        const int32_t hot = button_at(s.m_buttons, event.m_x, event.m_y);
        dirty = hot != s.m_hot;
        s.m_hot = hot;
        break;
    }
    case EventType::kMouseDown: {
        if (event.m_button != sys::gui::kButtonLeft) {
            break;
        }
        const int32_t button = button_at(s.m_buttons, event.m_x, event.m_y);
        if (button == kStart) {
            start_selected(s);
        } else if (button == kRefresh) {
            refresh(s);
            s.m_message_error = false;
            s.m_message.format("Refreshed");
        } else if (const int32_t row = row_at(s, event.m_x, event.m_y); row >= 0) {
            s.m_selected = row;
            if (s.m_clicks.press(row, sys::uptime_ms())) {
                start_selected(s);
            }
        }
        dirty = true;
        break;
    }
    case EventType::kMouseWheel: {
        const int32_t limit =
            static_cast<int32_t>(s.m_count) - static_cast<int32_t>(visible_rows());
        int32_t scroll = static_cast<int32_t>(s.m_scroll) + (event.m_wheel > 0 ? 3 : -3);
        scroll = scroll > limit ? limit : scroll;
        s.m_scroll = static_cast<size_t>(scroll < 0 ? 0 : scroll);
        if (s.m_selected >= 0 && (static_cast<size_t>(s.m_selected) < s.m_scroll ||
                                  static_cast<size_t>(s.m_selected) >=
                                      s.m_scroll + visible_rows())) {
            s.m_selected = static_cast<int32_t>(s.m_scroll);
        }
        dirty = true;
        break;
    }
    case EventType::kFocusOut:
        dirty = s.m_hot >= 0;
        s.m_hot = -1;
        break;
    default:
        break;
    }
    return true;
}

}  // namespace

void main(void*) {
    State s;
    sys::gui::WindowSpec spec;
    sys::copy_string("Applications", spec.m_title);
    spec.m_width = kWidth;
    spec.m_height = kHeight;
    spec.m_flags = sys::gui::kClosable | sys::gui::kMinimizable;
    spec.m_background = kBackground;
    spec.m_icon = sys::gui::Icon::kApplications;
    if (sys::gui::create_window(spec, s.m_window) != sys::Status::kOk) {
        return;
    }
    refresh(s);
    s.m_message.format("Select a program and press Start, Enter or double-click it.");
    redraw(s);
    for (;;) {
        bool dirty = collect(s);
        sys::gui::Event event;
        sys::Status status = sys::Status::kOk;
        while ((status = sys::gui::poll_event(s.m_window, event)) == sys::Status::kOk) {
            if (!handle(s, event, dirty)) {
                drawn(sys::gui::destroy_window(s.m_window));
                return;
            }
        }
        if (status == sys::Status::kBadHandle) {
            return;
        }
        if (dirty) {
            redraw(s);
        }
        sys::sleep_ms(kPollMs);
    }
}

}  // namespace valk::applications
