// The window manager (ROADMAP 6.5): the window table, the stacking order, focus,
// decorations, pointer handling and per-window event queues. The threading
// rules are in include/gui/window_manager.hpp.

#include "gui/window_manager.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/log.hpp"
#include "lib/ring_buffer.hpp"
#include "memory/heap.hpp"
#include "process/scheduler.hpp"
#include "time/timer.hpp"

namespace valk::gfx::wm {

using namespace valk::gfx::theme;

namespace {

enum class State : uint8_t {
    kFree,
    kOpen,
    kClosing,  // destroyed; reap() frees it
};

// What a point on a window is.
enum class Part : uint8_t {
    kNone,
    kClient,
    kTitle,
    kClose,
    kMaximize,
    kMinimize,
    kFrame,   // the border of a window that cannot be resized
    kBorder,  // a resizing edge: Hit::m_edges says which
};

constexpr uint8_t kEdgeLeft = 1u << 0;
constexpr uint8_t kEdgeRight = 1u << 1;
constexpr uint8_t kEdgeTop = 1u << 2;
constexpr uint8_t kEdgeBottom = 1u << 3;

struct Hit {
    Part m_part = Part::kNone;
    uint8_t m_edges = 0;
};

struct Window {
    State m_state = State::kFree;
    uint8_t m_generation = 1;
    uint32_t m_flags = 0;
    Icon m_icon = Icon::kApplication;
    char m_title[kMaxTitle + 1] = {};
    Rect m_frame;
    Rect m_restore_frame;  // before maximizing
    bool m_minimized = false;
    bool m_maximized = false;
    Color m_background = 0;
    Color* m_canvas = nullptr;
    Color* m_front = nullptr;
    int32_t m_client_width = 0;
    int32_t m_client_height = 0;
    KeyHandler m_key_handler = nullptr;
    ResizeHandler m_resize_handler = nullptr;
    sched::ThreadId m_owner = 0;  // the thread that created it
    lib::RingBuffer<Event, kEventQueueSize> m_events;
    sched::WaitQueue m_waiters;
};

// The table and the stacking order (bottom first). Every access is with
// interrupts off, except the compositor's reads of front buffers.
constinit Window windows[kMaxWindows];
constinit uint8_t z_order[kMaxWindows] = {};
constinit size_t z_count = 0;
constinit int32_t focused_slot = -1;

constinit Display* the_display = nullptr;
constinit Rect the_work_area;
constinit Rect the_taskbar;
constinit int32_t cascade_index = 0;
constinit bool initialized = false;

// The title button under the pointer, drawn highlighted.
constinit int32_t hover_slot = -1;
constinit Part hover_part = Part::kNone;

// A press that holds the pointer until its button comes up.
enum class DragKind : uint8_t {
    kNone,
    kMove,     // by the title bar
    kResize,   // by the border; m_outline is the new frame
    kButton,   // on a title button; it acts on release over the same button
    kClient,   // in the client area: mouse events go to the window
    kSwallow,  // anywhere else on a window: nothing until release
};

struct Drag {
    DragKind m_kind = DragKind::kNone;
    int32_t m_slot = -1;
    Point m_grab;           // pointer minus frame origin (move)
    Point m_start_pointer;  // where the press was (resize)
    Rect m_start_frame;
    uint8_t m_edges = 0;
    Part m_button = Part::kNone;
    Rect m_outline;
};
constinit Drag drag;

// The last press on a title bar, for double clicks.
constinit int32_t last_title_slot = -1;
constinit uint64_t last_title_ms = 0;

// What compose_windows() draws this frame: a copy taken by prepare_frame().
struct Visible {
    Rect m_frame;
    Color* m_front = nullptr;
    int32_t m_client_width = 0;
    int32_t m_client_height = 0;
    uint32_t m_flags = 0;
    Icon m_icon = Icon::kApplication;
    bool m_focused = false;
    bool m_maximized = false;
    Part m_hover = Part::kNone;
    char m_title[kMaxTitle + 1] = {};
};
constinit Visible visible[kMaxWindows];
constinit size_t visible_count = 0;
constinit Rect frame_outline;  // the resize outline this frame; empty if none

// ---- Small helpers ---------------------------------------------------------------------

[[nodiscard]] WindowHandle make_handle(size_t slot) {
    return (WindowHandle{windows[slot].m_generation} << 8) | static_cast<WindowHandle>(slot + 1);
}

// The open window that `handle` names, or nullptr. Interrupts off.
[[nodiscard]] Window* find(WindowHandle handle, size_t* slot_out = nullptr) {
    const size_t slot_plus_one = handle & 0xFF;
    if (slot_plus_one == 0 || slot_plus_one > kMaxWindows) {
        return nullptr;
    }
    const size_t slot = slot_plus_one - 1;
    Window& w = windows[slot];
    if (w.m_state != State::kOpen || w.m_generation != ((handle >> 8) & 0xFF)) {
        return nullptr;
    }
    if (slot_out != nullptr) {
        *slot_out = slot;
    }
    return &w;
}

template <size_t N>
void copy_title(char (&out)[N], lib::StringView text) {
    const size_t count = text.size() < N - 1 ? text.size() : N - 1;
    for (size_t i = 0; i < count; ++i) {
        const char c = text[i];
        out[i] = (c >= 0x20 && c <= 0x7E) ? c : ' ';
    }
    out[count] = '\0';
}

[[nodiscard]] size_t title_length(const char* title) {
    size_t n = 0;
    while (n < kMaxTitle && title[n] != '\0') {
        ++n;
    }
    return n;
}

[[nodiscard]] Color* alloc_pixels(int32_t width, int32_t height) {
    const size_t bytes =
        static_cast<size_t>(width) * static_cast<size_t>(height) * sizeof(Color);
    return static_cast<Color*>(heap::kmalloc(bytes));
}

void fill_pixels(Color* pixels, int32_t width, int32_t height, Color color) {
    const size_t count = static_cast<size_t>(width) * static_cast<size_t>(height);
    for (size_t i = 0; i < count; ++i) {
        pixels[i] = color;
    }
}

[[nodiscard]] Surface surface_of(Color* pixels, int32_t width, int32_t height) {
    const size_t count = static_cast<size_t>(width) * static_cast<size_t>(height);
    return Surface{lib::Span<Color>{pixels, count}, width, height, width};
}

void invalidate(const Rect& rect) {
    if (the_display != nullptr) {
        the_display->invalidate(rect);
    }
}

void invalidate_window(const Window& w) {
    invalidate(window_bounds(w.m_frame));
}

void invalidate_taskbar() {
    invalidate(the_taskbar);
}

// The four strips of a `thickness`-wide outline of `rect`.
void invalidate_outline(const Rect& rect, int32_t thickness) {
    if (rect.empty()) {
        return;
    }
    invalidate(Rect{rect.m_x, rect.m_y, rect.m_width, thickness});
    invalidate(Rect{rect.m_x, rect.bottom() - thickness, rect.m_width, thickness});
    invalidate(Rect{rect.m_x, rect.m_y, thickness, rect.m_height});
    invalidate(Rect{rect.right() - thickness, rect.m_y, thickness, rect.m_height});
}

// Queues `event` for the window's owner. A window with a key handler has no
// reader: it gets no events. Interrupts off; any context.
void post(Window& w, const Event& event) {
    if (w.m_key_handler != nullptr) {
        return;
    }
    static_cast<void>(w.m_events.push(event));  // a full queue drops it, counted
    sched::wake_all(w.m_waiters);
}

void post_simple(Window& w, EventType type) {
    Event event;
    event.m_type = type;
    post(w, event);
}

// ---- Stacking order and focus (interrupts off) ---------------------------------------

[[nodiscard]] int32_t z_index(size_t slot) {
    for (size_t i = 0; i < z_count; ++i) {
        if (z_order[i] == slot) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

void z_remove(size_t slot) {
    const int32_t index = z_index(slot);
    if (index < 0) {
        return;
    }
    for (size_t i = static_cast<size_t>(index); i + 1 < z_count; ++i) {
        z_order[i] = z_order[i + 1];
    }
    --z_count;
}

void z_push_top(size_t slot) {
    z_remove(slot);
    if (z_count < kMaxWindows) {
        z_order[z_count++] = static_cast<uint8_t>(slot);
    }
}

// The highest window that shows, other than `except`; -1 if none.
[[nodiscard]] int32_t topmost_shown(int32_t except) {
    for (size_t i = z_count; i > 0; --i) {
        const uint8_t slot = z_order[i - 1];
        if (static_cast<int32_t>(slot) != except && windows[slot].m_state == State::kOpen &&
            !windows[slot].m_minimized) {
            return slot;
        }
    }
    return -1;
}

void set_focus(int32_t slot) {
    if (slot == focused_slot) {
        return;
    }
    if (focused_slot >= 0) {
        Window& old = windows[focused_slot];
        if (old.m_state == State::kOpen) {
            post_simple(old, EventType::kFocusOut);
            invalidate_window(old);
        }
    }
    focused_slot = slot;
    if (slot >= 0) {
        Window& now = windows[slot];
        post_simple(now, EventType::kFocusIn);
        invalidate_window(now);
    }
    invalidate_taskbar();
}

void raise(size_t slot) {
    const int32_t index = z_index(slot);
    if (index >= 0 && static_cast<size_t>(index) + 1 == z_count) {
        return;  // on top already
    }
    z_push_top(slot);
    invalidate_window(windows[slot]);
}

void activate_slot(size_t slot) {
    Window& w = windows[slot];
    if (w.m_minimized) {
        w.m_minimized = false;
        invalidate_window(w);
        invalidate_taskbar();
    }
    raise(slot);
    set_focus(static_cast<int32_t>(slot));
}

void minimize_slot(size_t slot) {
    Window& w = windows[slot];
    if (w.m_minimized || (w.m_flags & kFlagMinimizable) == 0) {
        return;
    }
    w.m_minimized = true;
    invalidate_window(w);
    invalidate_taskbar();
    if (focused_slot == static_cast<int32_t>(slot)) {
        set_focus(topmost_shown(static_cast<int32_t>(slot)));
    }
    if (drag.m_slot == static_cast<int32_t>(slot)) {
        if (drag.m_kind == DragKind::kResize) {
            invalidate_outline(drag.m_outline, 2);
        }
        drag = Drag{};
    }
}

// ---- Geometry --------------------------------------------------------------------------

struct TitleButtons {
    Rect m_close;
    Rect m_maximize;
    Rect m_minimize;
};

// The title buttons, from the right: close, maximize, minimize; each only if
// the window has it (empty otherwise).
[[nodiscard]] TitleButtons title_buttons(const Rect& frame, uint32_t flags) {
    const Rect bar = title_bar_rect(frame);
    int32_t right = bar.right() - kTitleButtonMargin;
    const int32_t y = bar.m_y + (bar.m_height - kTitleButtonHeight) / 2;
    const auto next = [&right, y]() {
        right -= kTitleButtonWidth;
        const Rect button{right, y, kTitleButtonWidth, kTitleButtonHeight};
        right -= kTitleButtonGap;
        return button;
    };
    TitleButtons buttons;
    if ((flags & kFlagClosable) != 0) {
        buttons.m_close = next();
    }
    if ((flags & kFlagResizable) != 0) {
        buttons.m_maximize = next();
    }
    if ((flags & kFlagMinimizable) != 0) {
        buttons.m_minimize = next();
    }
    return buttons;
}

[[nodiscard]] bool resizable_now(const Window& w) {
    return (w.m_flags & kFlagResizable) != 0 && !w.m_maximized;
}

// The area where a press reaches the window: its frame, plus a grab margin
// around a window that can be resized.
[[nodiscard]] Rect reach_of(const Window& w) {
    return resizable_now(w) ? w.m_frame.inset(-kResizeGrab) : w.m_frame;
}

[[nodiscard]] Hit hit_test(const Window& w, Point p) {
    const Rect frame = w.m_frame;
    if (!reach_of(w).contains(p)) {
        return Hit{};
    }
    if (resizable_now(w)) {
        uint8_t edges = 0;
        if (p.m_x < frame.left() + kBorder) {
            edges |= kEdgeLeft;
        } else if (p.m_x >= frame.right() - kBorder) {
            edges |= kEdgeRight;
        }
        if (p.m_y < frame.top() + kBorder) {
            edges |= kEdgeTop;
        } else if (p.m_y >= frame.bottom() - kBorder) {
            edges |= kEdgeBottom;
        }
        // Near a corner, an edge press resizes both ways.
        if ((edges & (kEdgeLeft | kEdgeRight)) != 0) {
            if (p.m_y < frame.top() + kResizeCorner) {
                edges |= kEdgeTop;
            } else if (p.m_y >= frame.bottom() - kResizeCorner) {
                edges |= kEdgeBottom;
            }
        }
        if ((edges & (kEdgeTop | kEdgeBottom)) != 0) {
            if (p.m_x < frame.left() + kResizeCorner) {
                edges |= kEdgeLeft;
            } else if (p.m_x >= frame.right() - kResizeCorner) {
                edges |= kEdgeRight;
            }
        }
        if (edges != 0) {
            return Hit{Part::kBorder, edges};
        }
    }
    const TitleButtons buttons = title_buttons(frame, w.m_flags);
    if (buttons.m_close.contains(p)) {
        return Hit{Part::kClose};
    }
    if (buttons.m_maximize.contains(p)) {
        return Hit{Part::kMaximize};
    }
    if (buttons.m_minimize.contains(p)) {
        return Hit{Part::kMinimize};
    }
    if (title_bar_rect(frame).contains(p)) {
        return Hit{Part::kTitle};
    }
    if (client_rect(frame).contains(p)) {
        return Hit{Part::kClient};
    }
    return Hit{Part::kFrame};
}

// The highest shown window under `p`; -1 if none.
[[nodiscard]] int32_t window_at(Point p) {
    for (size_t i = z_count; i > 0; --i) {
        const uint8_t slot = z_order[i - 1];
        const Window& w = windows[slot];
        if (w.m_state == State::kOpen && !w.m_minimized && reach_of(w).contains(p)) {
            return slot;
        }
    }
    return -1;
}

// A frame moved so that its title bar stays reachable: its top inside the
// work area, and at least kKeepVisible pixels of it on the screen sideways.
[[nodiscard]] Rect keep_reachable(Rect frame) {
    const Rect& work = the_work_area;
    const int32_t max_y = work.bottom() - kBorder - kTitleBarHeight;
    if (frame.m_y > max_y) {
        frame.m_y = max_y;
    }
    if (frame.m_y < work.top()) {
        frame.m_y = work.top();
    }
    const int32_t min_x = work.left() + kKeepVisible - frame.m_width;
    const int32_t max_x = work.right() - kKeepVisible;
    if (frame.m_x < min_x) {
        frame.m_x = min_x;
    }
    if (frame.m_x > max_x) {
        frame.m_x = max_x;
    }
    return frame;
}

// The next automatic position: a cascade from the top left of the work area,
// starting over when a window of this size would not fit.
[[nodiscard]] Point cascade_position(int32_t frame_width, int32_t frame_height) {
    const Rect& work = the_work_area;
    for (int attempt = 0; attempt < 2; ++attempt) {
        const int32_t x = work.left() + kCascadeStart + cascade_index * kCascadeStep;
        const int32_t y = work.top() + kCascadeStart / 2 + cascade_index * kCascadeStep;
        if (x + frame_width <= work.right() && y + frame_height <= work.bottom()) {
            ++cascade_index;
            return Point{x, y};
        }
        cascade_index = 0;
    }
    // Too large for the cascade: the top left corner of the work area.
    return Point{work.left(), work.top()};
}

// The frame of a resize from `start` by (dx, dy) on `edges`, at least the
// minimum client size and inside the work area.
[[nodiscard]] Rect resized_frame(const Rect& start, uint8_t edges, int32_t dx, int32_t dy) {
    const Rect& work = the_work_area;
    const int32_t min_width = kMinClientWidth + 2 * kBorder;
    const int32_t min_height = kMinClientHeight + 2 * kBorder + kTitleBarHeight;
    int32_t left = start.left();
    int32_t top = start.top();
    int32_t right = start.right();
    int32_t bottom = start.bottom();
    if ((edges & kEdgeLeft) != 0) {
        left += dx;
        left = left < work.left() ? work.left() : left;
        left = left > right - min_width ? right - min_width : left;
    }
    if ((edges & kEdgeRight) != 0) {
        right += dx;
        right = right > work.right() ? work.right() : right;
        right = right < left + min_width ? left + min_width : right;
    }
    if ((edges & kEdgeTop) != 0) {
        top += dy;
        top = top < work.top() ? work.top() : top;
        top = top > bottom - min_height ? bottom - min_height : top;
    }
    if ((edges & kEdgeBottom) != 0) {
        bottom += dy;
        bottom = bottom > work.bottom() ? work.bottom() : bottom;
        bottom = bottom < top + min_height ? top + min_height : bottom;
    }
    return rect_from_edges(left, top, right, bottom);
}

// ---- Resizing: new buffers, outside the critical sections ----------------------------

// A frame change that needs new buffers, decided with interrupts off and
// carried out after (it allocates).
struct PendingResize {
    int32_t m_slot = -1;
    WindowHandle m_handle = kNoWindow;
    Rect m_frame;
};

// Gives the window `frame`, with new buffers for the new client size; the
// old contents are kept at the top left. Desktop thread, interrupts on.
void apply_resize(const PendingResize& request) {
    if (request.m_slot < 0) {
        return;
    }
    const Rect client = client_rect(request.m_frame);
    const int32_t width = client.m_width;
    const int32_t height = client.m_height;
    if (width <= 0 || height <= 0) {
        return;
    }

    Color* canvas = alloc_pixels(width, height);
    Color* front = alloc_pixels(width, height);
    Color* old_canvas = nullptr;
    Color* old_front = nullptr;
    {
        const arch::InterruptGuard guard;
        Window* const w = find(request.m_handle);
        if (w == nullptr || canvas == nullptr || front == nullptr) {
            old_canvas = canvas;  // freed below: the window is gone, or no memory
            old_front = front;
            if (w != nullptr) {
                log::warn("wm: no memory to resize \"%s\" to %dx%d",
                          lib::StringView{w->m_title}, width, height);
            }
        } else {
            // Contents copied with interrupts off: the owner paints with
            // interrupts off too, so it never paints into a buffer being replaced.
            fill_pixels(canvas, width, height, w->m_background);
            fill_pixels(front, width, height, w->m_background);
            Surface new_canvas = surface_of(canvas, width, height);
            Surface new_front = surface_of(front, width, height);
            const Rect old_client{0, 0, w->m_client_width, w->m_client_height};
            new_canvas.blit(surface_of(w->m_canvas, w->m_client_width, w->m_client_height),
                            old_client, Point{});
            new_front.blit(surface_of(w->m_front, w->m_client_width, w->m_client_height),
                           old_client, Point{});
            invalidate_window(*w);
            old_canvas = w->m_canvas;
            old_front = w->m_front;
            w->m_canvas = canvas;
            w->m_front = front;
            w->m_client_width = width;
            w->m_client_height = height;
            w->m_frame = request.m_frame;
            invalidate_window(*w);
            if (w->m_resize_handler != nullptr) {
                // Before the old buffers are freed, and with interrupts still
                // off, so no draw into them can come between.
                w->m_resize_handler(request.m_handle, Point{width, height});
            } else {
                Event event;
                event.m_type = EventType::kResize;
                event.m_size = Point{width, height};
                post(*w, event);
            }
        }
    }
    heap::kfree(old_canvas);
    heap::kfree(old_front);
}

// Maximizes or restores; interrupts off. Fills `pending` with the new frame.
void toggle_maximize_slot(size_t slot, PendingResize& pending) {
    Window& w = windows[slot];
    if ((w.m_flags & kFlagResizable) == 0) {
        return;
    }
    Rect target;
    if (w.m_maximized) {
        w.m_maximized = false;
        target = w.m_restore_frame;
    } else {
        w.m_restore_frame = w.m_frame;
        w.m_maximized = true;
        target = the_work_area;
    }
    pending = PendingResize{static_cast<int32_t>(slot), make_handle(slot), target};
    invalidate_window(w);
}

// ---- Pointer handling (interrupts off) ------------------------------------------------

void set_hover(int32_t slot, Part part) {
    if (slot == hover_slot && part == hover_part) {
        return;
    }
    if (hover_slot >= 0 && windows[hover_slot].m_state == State::kOpen) {
        invalidate(title_bar_rect(windows[hover_slot].m_frame));
    }
    hover_slot = slot;
    hover_part = part;
    if (slot >= 0) {
        invalidate(title_bar_rect(windows[slot].m_frame));
    }
}

[[nodiscard]] Point to_client(const Window& w, Point screen) {
    const Rect client = client_rect(w.m_frame);
    return Point{screen.m_x - client.m_x, screen.m_y - client.m_y};
}

void post_mouse(Window& w, EventType type, const Pointer& p, uint8_t button) {
    Event event;
    event.m_type = type;
    event.m_position = to_client(w, p.m_position);
    event.m_buttons = p.m_buttons;
    event.m_button = button;
    event.m_wheel = p.m_wheel;
    post(w, event);
}

// The lowest button set in `buttons` (one event per button).
[[nodiscard]] uint8_t lowest_button(uint8_t buttons) {
    return static_cast<uint8_t>(buttons & -buttons);
}

void end_drag() {
    if (drag.m_kind == DragKind::kResize) {
        invalidate_outline(drag.m_outline, 2);
    }
    drag = Drag{};
}

// A report while a drag holds the pointer.
void continue_drag(const Pointer& p, PendingResize& pending) {
    const int32_t slot = drag.m_slot;
    if (slot < 0 || windows[slot].m_state != State::kOpen) {
        end_drag();  // the window went away
        return;
    }
    Window& w = windows[slot];
    switch (drag.m_kind) {
    case DragKind::kMove: {
        if (p.m_moved) {
            const Rect moved = keep_reachable(Rect{p.m_position.m_x - drag.m_grab.m_x,
                                                   p.m_position.m_y - drag.m_grab.m_y,
                                                   w.m_frame.m_width, w.m_frame.m_height});
            if (moved.origin() != w.m_frame.origin()) {
                invalidate_window(w);
                w.m_frame = moved;
                invalidate_window(w);
            }
        }
        break;
    }
    case DragKind::kResize: {
        if (p.m_moved) {
            const Rect outline = resized_frame(drag.m_start_frame, drag.m_edges,
                                               p.m_position.m_x - drag.m_start_pointer.m_x,
                                               p.m_position.m_y - drag.m_start_pointer.m_y);
            if (outline != drag.m_outline) {
                invalidate_outline(drag.m_outline, 2);
                drag.m_outline = outline;
                invalidate_outline(drag.m_outline, 2);
            }
        }
        if ((p.m_released & drivers::kMouseLeft) != 0 && drag.m_outline != w.m_frame) {
            pending = PendingResize{slot, make_handle(static_cast<size_t>(slot)), drag.m_outline};
        }
        break;
    }
    case DragKind::kButton: {
        const Hit hit = hit_test(w, p.m_position);
        set_hover(hit.m_part == drag.m_button ? slot : -1, drag.m_button);
        if ((p.m_released & drivers::kMouseLeft) != 0 && hit.m_part == drag.m_button) {
            switch (drag.m_button) {
            case Part::kClose:
                post_simple(w, EventType::kClose);
                break;
            case Part::kMaximize:
                toggle_maximize_slot(static_cast<size_t>(slot), pending);
                break;
            case Part::kMinimize:
                minimize_slot(static_cast<size_t>(slot));
                break;
            default:
                break;
            }
        }
        break;
    }
    case DragKind::kClient: {
        if (p.m_moved) {
            post_mouse(w, EventType::kMouseMove, p, 0);
        }
        if (p.m_wheel != 0) {
            post_mouse(w, EventType::kMouseWheel, p, 0);
        }
        for (uint8_t up = p.m_released; up != 0; up = static_cast<uint8_t>(up & (up - 1))) {
            post_mouse(w, EventType::kMouseUp, p, lowest_button(up));
        }
        for (uint8_t down = p.m_pressed; down != 0;
             down = static_cast<uint8_t>(down & (down - 1))) {
            post_mouse(w, EventType::kMouseDown, p, lowest_button(down));
        }
        break;
    }
    case DragKind::kSwallow:
    case DragKind::kNone:
        break;
    }
    if (drag.m_kind != DragKind::kNone && p.m_buttons == 0) {
        end_drag();
    }
}

// A press on window `slot` with no drag going on.
void begin_press(size_t slot, const Pointer& p, PendingResize& pending) {
    Window& w = windows[slot];
    activate_slot(slot);
    const Hit hit = hit_test(w, p.m_position);
    drag = Drag{};
    drag.m_slot = static_cast<int32_t>(slot);
    drag.m_kind = DragKind::kSwallow;

    if ((p.m_pressed & drivers::kMouseLeft) == 0) {
        // Right or middle button: only the client area cares.
        if (hit.m_part == Part::kClient) {
            drag.m_kind = DragKind::kClient;
            post_mouse(w, EventType::kMouseDown, p, lowest_button(p.m_pressed));
        }
        return;
    }
    switch (hit.m_part) {
    case Part::kClose:
    case Part::kMaximize:
    case Part::kMinimize:
        drag.m_kind = DragKind::kButton;
        drag.m_button = hit.m_part;
        set_hover(static_cast<int32_t>(slot), hit.m_part);
        break;
    case Part::kTitle: {
        const uint64_t now = timer::uptime_ms();
        const bool double_click = last_title_slot == static_cast<int32_t>(slot) &&
                                  now - last_title_ms <= kDoubleClickMs;
        last_title_slot = static_cast<int32_t>(slot);
        last_title_ms = now;
        if (double_click && (w.m_flags & kFlagResizable) != 0) {
            last_title_slot = -1;
            toggle_maximize_slot(slot, pending);
        } else if (!w.m_maximized) {
            drag.m_kind = DragKind::kMove;
            drag.m_grab = Point{p.m_position.m_x - w.m_frame.m_x, p.m_position.m_y - w.m_frame.m_y};
        }
        break;
    }
    case Part::kBorder:
        drag.m_kind = DragKind::kResize;
        drag.m_edges = hit.m_edges;
        drag.m_start_pointer = p.m_position;
        drag.m_start_frame = w.m_frame;
        drag.m_outline = w.m_frame;
        invalidate_outline(drag.m_outline, 2);
        break;
    case Part::kClient:
        drag.m_kind = DragKind::kClient;
        post_mouse(w, EventType::kMouseDown, p, drivers::kMouseLeft);
        break;
    case Part::kFrame:
    case Part::kNone:
        break;
    }
}

bool pointer_locked(const Pointer& p, PendingResize& pending) {
    if (drag.m_kind != DragKind::kNone) {
        continue_drag(p, pending);
        return true;
    }
    const int32_t slot = window_at(p.m_position);
    if (slot < 0) {
        set_hover(-1, Part::kNone);
        return false;
    }
    Window& w = windows[slot];
    const Hit hit = hit_test(w, p.m_position);
    const bool on_button = hit.m_part == Part::kClose || hit.m_part == Part::kMaximize ||
                           hit.m_part == Part::kMinimize;
    set_hover(on_button ? slot : -1, on_button ? hit.m_part : Part::kNone);

    if (p.m_pressed != 0) {
        begin_press(static_cast<size_t>(slot), p, pending);
        if (p.m_buttons == 0) {
            end_drag();  // pressed and released in one report
        }
        return true;
    }
    if (hit.m_part == Part::kClient) {
        if (p.m_moved) {
            post_mouse(w, EventType::kMouseMove, p, 0);
        }
        if (p.m_wheel != 0) {
            post_mouse(w, EventType::kMouseWheel, p, 0);
        }
    }
    return true;
}

// ---- Drawing the frame ----------------------------------------------------------------

void draw_title_button(Surface& target, const Rect& button, Part part, const Visible& v) {
    if (button.empty()) {
        return;
    }
    const bool hovered = v.m_hover == part;
    if (hovered) {
        if (part == Part::kClose) {
            target.fill_rect(button, kCloseButtonHover);
        } else {
            target.blend_rect(button, kTitleButtonHover, kHoverAlpha);
        }
    }
    const Color ink = v.m_focused || hovered ? kTitleTextActive : kTitleTextInactive;
    const int32_t cx = button.m_x + button.m_width / 2;
    const int32_t cy = button.m_y + button.m_height / 2;
    switch (part) {
    case Part::kClose:
        for (int32_t d = 0; d < 2; ++d) {
            target.draw_line(Point{cx - 4 + d, cy - 4}, Point{cx + 3 + d, cy + 3}, ink);
            target.draw_line(Point{cx + 3 + d, cy - 4}, Point{cx - 4 + d, cy + 3}, ink);
        }
        break;
    case Part::kMaximize:
        if (v.m_maximized) {
            // Restore: two overlapping windows.
            target.draw_rect(Rect{cx - 2, cy - 5, 8, 7}, ink);
            target.fill_rect(Rect{cx - 5, cy - 2, 8, 7}, ink);
            target.fill_rect(Rect{cx - 4, cy, 6, 4},
                             v.m_focused ? kTitleActiveRight : kTitleInactiveRight);
        } else {
            target.draw_rect(Rect{cx - 5, cy - 4, 10, 9}, ink);
            target.draw_hline(cx - 5, cy - 3, 10, ink);
        }
        break;
    case Part::kMinimize:
        target.fill_rect(Rect{cx - 5, cy + 2, 10, 2}, ink);
        break;
    default:
        break;
    }
}

void draw_window(Surface& target, const Visible& v) {
    const Rect frame = v.m_frame;
    if (!window_bounds(frame).intersects(target.clip())) {
        return;
    }
    // Drop shadow along the right and bottom edges.
    target.blend_rect(Rect{frame.right(), frame.m_y + kShadowOffset, kShadowOffset,
                           frame.m_height - kShadowOffset},
                      kShadow, kShadowAlpha);
    target.blend_rect(Rect{frame.m_x + kShadowOffset, frame.bottom(), frame.m_width,
                           kShadowOffset},
                      kShadow, kShadowAlpha);

    // Outline and border.
    target.draw_rect(frame, kWindowOutline);
    target.draw_frame(frame.inset(1), kBorder - 1,
                      v.m_focused ? kWindowBorderActive : kWindowBorderInactive);

    // Title bar: gradient, icon, title, buttons.
    const Rect bar = title_bar_rect(frame);
    target.fill_gradient_h(bar, v.m_focused ? kTitleActiveLeft : kTitleInactiveLeft,
                           v.m_focused ? kTitleActiveRight : kTitleInactiveRight);
    const TitleButtons buttons = title_buttons(frame, v.m_flags);
    draw_title_button(target, buttons.m_close, Part::kClose, v);
    draw_title_button(target, buttons.m_maximize, Part::kMaximize, v);
    draw_title_button(target, buttons.m_minimize, Part::kMinimize, v);

    int32_t text_right = bar.right() - kTitleButtonMargin;
    const Rect all_buttons[] = {buttons.m_close, buttons.m_maximize, buttons.m_minimize};
    for (const Rect& button : all_buttons) {
        if (!button.empty() && button.m_x < text_right) {
            text_right = button.m_x;
        }
    }
    {
        const Rect text_area = rect_from_edges(bar.m_x, bar.m_y, text_right - 4, bar.bottom());
        const ClipScope clip{target, text_area};
        const int32_t icon_y = bar.m_y + (bar.m_height - kSmallIconSize) / 2;
        draw_icon(target, v.m_icon, Point{bar.m_x + 4, icon_y}, kSmallIconSize);
        const int32_t text_x = bar.m_x + 4 + kSmallIconSize + 6;
        const int32_t text_y = bar.m_y + (bar.m_height - Surface::text_height()) / 2;
        const lib::StringView title{v.m_title, title_length(v.m_title)};
        if (v.m_focused) {
            target.draw_text(Point{text_x + 1, text_y + 1}, title, kTextShadow);
        }
        target.draw_text(Point{text_x, text_y}, title,
                         v.m_focused ? kTitleTextActive : kTitleTextInactive);
    }

    // Client area: the front buffer.
    const Rect client = client_rect(frame);
    if (v.m_front != nullptr) {
        const Surface front = surface_of(v.m_front, v.m_client_width, v.m_client_height);
        target.blit(front, Rect{0, 0, v.m_client_width, v.m_client_height}, client.origin());
    }
}

}  // namespace

// ---- Public interface ----------------------------------------------------------------

lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kNotReady:
        return "no window manager";
    case Status::kInvalidHandle:
        return "no such window";
    case Status::kInvalidArgument:
        return "invalid window size or flags";
    case Status::kNoWindowSlot:
        return "too many windows";
    case Status::kNoMemory:
        return "out of memory for window buffers";
    case Status::kNoEvent:
        return "no event";
    }
    return "unknown status";
}

void init(Display& display, const Rect& work_area, const Rect& taskbar) {
    const arch::InterruptGuard guard;
    the_display = &display;
    the_work_area = work_area;
    the_taskbar = taskbar;
    initialized = true;
}

bool ready() {
    return initialized;
}

Status create(const WindowSpec& spec, WindowHandle& out) {
    if (!initialized) {
        return Status::kNotReady;
    }
    const int32_t max_width = the_display->width();
    const int32_t max_height = the_display->height();
    constexpr uint32_t kKnownFlags = kFlagClosable | kFlagMinimizable | kFlagResizable;
    if (spec.m_width <= 0 || spec.m_height <= 0 || spec.m_width > max_width ||
        spec.m_height > max_height || (spec.m_flags & ~kKnownFlags) != 0) {
        return Status::kInvalidArgument;
    }

    // The buffers first, with interrupts on: the heap may have to grow.
    Color* const canvas = alloc_pixels(spec.m_width, spec.m_height);
    Color* const front = alloc_pixels(spec.m_width, spec.m_height);
    if (canvas == nullptr || front == nullptr) {
        heap::kfree(canvas);
        heap::kfree(front);
        return Status::kNoMemory;
    }
    fill_pixels(canvas, spec.m_width, spec.m_height, spec.m_background);
    fill_pixels(front, spec.m_width, spec.m_height, spec.m_background);

    {
        const arch::InterruptGuard guard;
        size_t slot = kMaxWindows;
        for (size_t i = 0; i < kMaxWindows; ++i) {
            if (windows[i].m_state == State::kFree) {
                slot = i;
                break;
            }
        }
        if (slot < kMaxWindows) {
            Window& w = windows[slot];
            w.m_flags = spec.m_flags;
            w.m_icon = spec.m_icon;
            copy_title(w.m_title, spec.m_title);
            const Rect size_only = frame_for_client(Point{}, spec.m_width, spec.m_height);
            Point origin{spec.m_x, spec.m_y};
            if (spec.m_x == kAutoPosition || spec.m_y == kAutoPosition) {
                origin = cascade_position(size_only.m_width, size_only.m_height);
            }
            w.m_frame = keep_reachable(frame_for_client(origin, spec.m_width, spec.m_height));
            w.m_restore_frame = w.m_frame;
            w.m_minimized = false;
            w.m_maximized = false;
            w.m_background = spec.m_background;
            w.m_canvas = canvas;
            w.m_front = front;
            w.m_client_width = spec.m_width;
            w.m_client_height = spec.m_height;
            w.m_key_handler = spec.m_key_handler;
            w.m_resize_handler = spec.m_resize_handler;
            w.m_owner = sched::current_id();
            w.m_state = State::kOpen;
            z_push_top(slot);
            invalidate_window(w);
            set_focus(static_cast<int32_t>(slot));
            invalidate_taskbar();
            out = make_handle(slot);
            return Status::kOk;
        }
    }
    heap::kfree(canvas);
    heap::kfree(front);
    return Status::kNoWindowSlot;
}

Status destroy(WindowHandle window) {
    const arch::InterruptGuard guard;
    size_t slot = 0;
    Window* const w = find(window, &slot);
    if (w == nullptr) {
        return initialized ? Status::kInvalidHandle : Status::kNotReady;
    }
    w->m_state = State::kClosing;
    z_remove(slot);
    invalidate_window(*w);
    invalidate_taskbar();
    if (focused_slot == static_cast<int32_t>(slot)) {
        focused_slot = -1;
        set_focus(topmost_shown(-1));
    }
    if (hover_slot == static_cast<int32_t>(slot)) {
        hover_slot = -1;
        hover_part = Part::kNone;
    }
    if (drag.m_slot == static_cast<int32_t>(slot)) {
        end_drag();
    }
    sched::wake_all(w->m_waiters);
    return Status::kOk;
}

size_t destroy_windows_of(sched::ThreadId owner) {
    if (owner == 0) {
        return 0;  // thread 0 never ends; its windows (the terminal) stay
    }
    const arch::InterruptGuard guard;
    size_t count = 0;
    for (size_t slot = 0; slot < kMaxWindows; ++slot) {
        if (windows[slot].m_state == State::kOpen && windows[slot].m_owner == owner &&
            destroy(make_handle(slot)) == Status::kOk) {
            ++count;
        }
    }
    return count;
}

Status set_title(WindowHandle window, lib::StringView title) {
    const arch::InterruptGuard guard;
    Window* const w = find(window);
    if (w == nullptr) {
        return initialized ? Status::kInvalidHandle : Status::kNotReady;
    }
    copy_title(w->m_title, title);
    invalidate(title_bar_rect(w->m_frame));
    invalidate_taskbar();
    return Status::kOk;
}

Status client_size(WindowHandle window, Point& size) {
    const arch::InterruptGuard guard;
    const Window* const w = find(window);
    if (w == nullptr) {
        return initialized ? Status::kInvalidHandle : Status::kNotReady;
    }
    size = Point{w->m_client_width, w->m_client_height};
    return Status::kOk;
}

Status paint(WindowHandle window, Painter painter, const void* context) {
    if (painter == nullptr) {
        return Status::kInvalidArgument;
    }
    const arch::InterruptGuard guard;
    Window* const w = find(window);
    if (w == nullptr) {
        return initialized ? Status::kInvalidHandle : Status::kNotReady;
    }
    Surface canvas = surface_of(w->m_canvas, w->m_client_width, w->m_client_height);
    painter(canvas, context);
    return Status::kOk;
}

Status present(WindowHandle window) {
    return present_rect(window, Rect{0, 0, INT32_MAX / 2, INT32_MAX / 2});
}

Status present_rect(WindowHandle window, const Rect& rect) {
    const arch::InterruptGuard guard;
    Window* const w = find(window);
    if (w == nullptr) {
        return initialized ? Status::kInvalidHandle : Status::kNotReady;
    }
    const Rect area = rect.intersect(Rect{0, 0, w->m_client_width, w->m_client_height});
    if (area.empty()) {
        return Status::kOk;
    }
    Surface front = surface_of(w->m_front, w->m_client_width, w->m_client_height);
    front.blit(surface_of(w->m_canvas, w->m_client_width, w->m_client_height), area,
               area.origin());
    if (!w->m_minimized) {
        const Rect client = client_rect(w->m_frame);
        invalidate(area.translated(client.m_x, client.m_y));
    }
    return Status::kOk;
}

Status poll_event(WindowHandle window, Event& out) {
    const arch::InterruptGuard guard;
    Window* const w = find(window);
    if (w == nullptr) {
        return initialized ? Status::kInvalidHandle : Status::kNotReady;
    }
    return w->m_events.pop(out) ? Status::kOk : Status::kNoEvent;
}

Status wait_event(WindowHandle window, Event& out) {
    for (;;) {
        const arch::InterruptGuard guard;
        Window* const w = find(window);
        if (w == nullptr) {
            return initialized ? Status::kInvalidHandle : Status::kNotReady;
        }
        if (w->m_events.pop(out)) {
            return Status::kOk;
        }
        if (!sched::running()) {
            return Status::kNoEvent;  // nothing can post before the scheduler runs
        }
        sched::wait(w->m_waiters);  // interrupts off again on return
    }
}

Status canvas(WindowHandle window, Surface& out) {
    const arch::InterruptGuard guard;
    Window* const w = find(window);
    if (w == nullptr) {
        return initialized ? Status::kInvalidHandle : Status::kNotReady;
    }
    if ((w->m_flags & kFlagClosable) != 0) {
        return Status::kInvalidArgument;
    }
    out = surface_of(w->m_canvas, w->m_client_width, w->m_client_height);
    return Status::kOk;
}

void reap() {
    for (size_t slot = 0; slot < kMaxWindows; ++slot) {
        Color* canvas = nullptr;
        Color* front = nullptr;
        {
            const arch::InterruptGuard guard;
            Window& w = windows[slot];
            if (w.m_state != State::kClosing) {
                continue;
            }
            canvas = w.m_canvas;
            front = w.m_front;
            w.m_canvas = nullptr;
            w.m_front = nullptr;
            w.m_key_handler = nullptr;
            w.m_resize_handler = nullptr;
            w.m_owner = 0;
            Event discarded;
            while (w.m_events.pop(discarded)) {
            }
            w.m_generation = static_cast<uint8_t>(w.m_generation + 1);
            if (w.m_generation == 0) {
                w.m_generation = 1;
            }
            w.m_state = State::kFree;
        }
        heap::kfree(canvas);
        heap::kfree(front);
    }
}

bool handle_pointer(const Pointer& pointer) {
    PendingResize pending;
    bool consumed = false;
    {
        const arch::InterruptGuard guard;
        consumed = pointer_locked(pointer, pending);
    }
    apply_resize(pending);
    return consumed;
}

bool has_capture() {
    return drag.m_kind != DragKind::kNone;
}

void clear_hover() {
    const arch::InterruptGuard guard;
    set_hover(-1, Part::kNone);
}

void deliver_key(const drivers::KeyEvent& event) {
    KeyHandler handler = nullptr;
    {
        const arch::InterruptGuard guard;
        if (focused_slot < 0) {
            return;
        }
        Window& w = windows[focused_slot];
        if (w.m_state != State::kOpen) {
            return;
        }
        handler = w.m_key_handler;
        if (handler == nullptr) {
            Event key;
            key.m_type = EventType::kKey;
            key.m_key = event;
            post(w, key);
            return;
        }
    }
    handler(event);
}

void activate(WindowHandle window) {
    const arch::InterruptGuard guard;
    size_t slot = 0;
    if (find(window, &slot) != nullptr) {
        activate_slot(slot);
    }
}

void minimize(WindowHandle window) {
    const arch::InterruptGuard guard;
    size_t slot = 0;
    if (find(window, &slot) != nullptr) {
        minimize_slot(slot);
    }
}

void toggle_maximize(WindowHandle window) {
    PendingResize pending;
    {
        const arch::InterruptGuard guard;
        size_t slot = 0;
        if (find(window, &slot) != nullptr) {
            toggle_maximize_slot(slot, pending);
        }
    }
    apply_resize(pending);
}

void request_close(WindowHandle window) {
    const arch::InterruptGuard guard;
    Window* const w = find(window);
    if (w != nullptr && (w->m_flags & kFlagClosable) != 0) {
        post_simple(*w, EventType::kClose);
    }
}

void cycle_focus() {
    const arch::InterruptGuard guard;
    if (z_count < 2) {
        if (z_count == 1) {
            activate_slot(z_order[0]);
        }
        return;
    }
    activate_slot(z_order[0]);
}

WindowHandle focused() {
    const arch::InterruptGuard guard;
    return focused_slot >= 0 ? make_handle(static_cast<size_t>(focused_slot)) : kNoWindow;
}

size_t list_windows(lib::Span<WindowSummary> out) {
    const arch::InterruptGuard guard;
    size_t count = 0;
    for (size_t slot = 0; slot < kMaxWindows && count < out.size(); ++slot) {
        const Window& w = windows[slot];
        if (w.m_state != State::kOpen) {
            continue;
        }
        WindowSummary& summary = out[count++];
        summary.m_handle = make_handle(slot);
        copy_title(summary.m_title, lib::StringView{w.m_title, title_length(w.m_title)});
        summary.m_icon = w.m_icon;
        summary.m_focused = focused_slot == static_cast<int32_t>(slot);
        summary.m_minimized = w.m_minimized;
    }
    return count;
}

size_t open_window_count() {
    const arch::InterruptGuard guard;
    size_t count = 0;
    for (const Window& w : windows) {
        count += w.m_state == State::kOpen ? 1 : 0;
    }
    return count;
}

void prepare_frame() {
    const arch::InterruptGuard guard;
    visible_count = 0;
    for (size_t i = 0; i < z_count; ++i) {
        const uint8_t slot = z_order[i];
        const Window& w = windows[slot];
        if (w.m_state != State::kOpen || w.m_minimized) {
            continue;
        }
        Visible& v = visible[visible_count++];
        v.m_frame = w.m_frame;
        v.m_front = w.m_front;
        v.m_client_width = w.m_client_width;
        v.m_client_height = w.m_client_height;
        v.m_flags = w.m_flags;
        v.m_icon = w.m_icon;
        v.m_focused = focused_slot == static_cast<int32_t>(slot);
        v.m_maximized = w.m_maximized;
        v.m_hover = hover_slot == static_cast<int32_t>(slot) ? hover_part : Part::kNone;
        for (size_t c = 0; c <= kMaxTitle; ++c) {
            v.m_title[c] = w.m_title[c];
        }
    }
    frame_outline = drag.m_kind == DragKind::kResize ? drag.m_outline : Rect{};
}

void compose_windows(Surface& target, const Rect& clip) {
    const ClipScope scope{target, clip};
    for (size_t i = 0; i < visible_count; ++i) {
        draw_window(target, visible[i]);
    }
}

void compose_overlay(Surface& target, const Rect& clip) {
    if (frame_outline.empty()) {
        return;
    }
    const ClipScope scope{target, clip};
    target.draw_frame(frame_outline, 2, kResizeOutline);
}

}  // namespace valk::gfx::wm
