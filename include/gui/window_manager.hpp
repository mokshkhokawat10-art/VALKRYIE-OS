#pragma once

// The window manager (ROADMAP 6.5, ARCHITECTURE.md §10): windows, their stacking
// order, keyboard focus, decorations (frame, title bar, buttons), moving,
// resizing, minimizing and maximizing, and one event queue per window.
//
// A window is a client area of width x height pixels with two buffers: the
// canvas, which its owner draws into through paint(), and the front buffer,
// which the compositor shows. present() copies the canvas to the front buffer,
// so a window never shows a half-drawn state. The frame around the client
// area (border and title bar) is drawn by the window manager itself.
//
// Threads. Applications call the "any thread" functions, through the GUI
// service (include/sys/gui.hpp); the desktop thread calls the rest. All window
// state changes with interrupts off (one CPU: that is the lock), including
// paint() and present(), which are bounded by the window's size. Buffers are
// replaced (resize) or freed (reap() after destroy()) by the desktop thread
// only, so the compositor, which runs in that thread with interrupts on, reads
// buffers that cannot vanish under it.

#include <stddef.h>
#include <stdint.h>

#include "drivers/keyboard.hpp"
#include "gui/color.hpp"
#include "gui/display.hpp"
#include "gui/event.hpp"
#include "gui/geometry.hpp"
#include "gui/icons.hpp"
#include "gui/surface.hpp"
#include "gui/theme.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "process/scheduler.hpp"

namespace valk::gfx::wm {

// A window's identity: its slot and the slot's generation, so that the handle
// of a destroyed window never names the window that reuses its slot. 0 is none.
using WindowHandle = uint32_t;
inline constexpr WindowHandle kNoWindow = 0;

inline constexpr size_t kMaxWindows = 16;
inline constexpr size_t kMaxTitle = 47;
inline constexpr size_t kEventQueueSize = 64;  // a full queue drops new events
inline constexpr int32_t kAutoPosition = INT32_MIN;

// WindowSpec::m_flags.
inline constexpr uint32_t kFlagClosable = 1u << 0;     // a close button; Alt+F4
inline constexpr uint32_t kFlagMinimizable = 1u << 1;  // a minimize button
inline constexpr uint32_t kFlagResizable = 1u << 2;    // border drag, maximize button

enum class Status : uint8_t {
    kOk,
    kNotReady,         // no window manager: the desktop is not running
    kInvalidHandle,    // no such window, or it was destroyed
    kInvalidArgument,  // a size outside 1 to the screen's size, or a bad flag
    kNoWindowSlot,     // kMaxWindows windows exist
    kNoMemory,         // no memory for the window's buffers
    kNoEvent,          // poll_event(): the queue is empty
};

[[nodiscard]] lib::StringView status_name(Status status);

// Keys typed into a window that has one go to it instead of the event queue.
// The terminal window passes them to the shell's line input this way.
using KeyHandler = void (*)(const drivers::KeyEvent& event);

// Draws on a window's canvas, with `context` from the caller; see paint().
using Painter = void (*)(Surface& canvas, const void* context);

// Called instead of posting a kResize event when a window that has one got
// new buffers for a new client size `size`: by the desktop thread, with
// interrupts off, right after the swap. It redraws the window and must not
// block (the terminal window re-lays its text out this way).
using ResizeHandler = void (*)(WindowHandle window, Point size);

struct WindowSpec {
    lib::StringView m_title;
    int32_t m_x = kAutoPosition;  // the frame's top left corner, screen coordinates
    int32_t m_y = kAutoPosition;
    int32_t m_width = 0;          // the client area
    int32_t m_height = 0;
    uint32_t m_flags = 0;
    Color m_background = theme::kClientBackground;
    Icon m_icon = Icon::kApplication;  // in the title bar and on the taskbar
    KeyHandler m_key_handler = nullptr;
    ResizeHandler m_resize_handler = nullptr;
};

// ---- Geometry: the frame around a client area -----------------------------------------

[[nodiscard]] constexpr Rect frame_for_client(Point origin, int32_t width, int32_t height) {
    return Rect{origin.m_x, origin.m_y, width + 2 * theme::kBorder,
                height + 2 * theme::kBorder + theme::kTitleBarHeight};
}

[[nodiscard]] constexpr Rect client_rect(const Rect& frame) {
    return Rect{frame.m_x + theme::kBorder, frame.m_y + theme::kBorder + theme::kTitleBarHeight,
                frame.m_width - 2 * theme::kBorder,
                frame.m_height - 2 * theme::kBorder - theme::kTitleBarHeight};
}

[[nodiscard]] constexpr Rect title_bar_rect(const Rect& frame) {
    return Rect{frame.m_x + theme::kBorder, frame.m_y + theme::kBorder,
                frame.m_width - 2 * theme::kBorder, theme::kTitleBarHeight};
}

// What a window covers on the screen: its frame and its drop shadow.
[[nodiscard]] constexpr Rect window_bounds(const Rect& frame) {
    return Rect{frame.m_x, frame.m_y, frame.m_width + theme::kShadowOffset,
                frame.m_height + theme::kShadowOffset};
}

// ---- Start ---------------------------------------------------------------------------

// Starts the window manager on `display`. Windows live in `work_area` (the
// screen without the taskbar); `taskbar` is redrawn whenever the list of
// windows, a title or the focus changes. Once, before any create().
void init(Display& display, const Rect& work_area, const Rect& taskbar);

[[nodiscard]] bool ready();

// ---- Any thread ------------------------------------------------------------------------

// A new window, on top and focused, its client area filled with its background.
// The calling thread owns it: when that thread ends, the window is destroyed.
[[nodiscard]] Status create(const WindowSpec& spec, WindowHandle& out);

// Closes the window at once; its memory is freed later by the desktop thread.
// Threads waiting in wait_event() on it return kInvalidHandle.
[[nodiscard]] Status destroy(WindowHandle window);

// Destroys every window that thread `owner` created; returns how many. For the
// scheduler's exit hook (sched::set_exit_hook()): any context, it only marks.
size_t destroy_windows_of(sched::ThreadId owner);

[[nodiscard]] Status set_title(WindowHandle window, lib::StringView title);

// The client area's size: width in m_x, height in m_y.
[[nodiscard]] Status client_size(WindowHandle window, Point& size);

// Calls `painter(canvas, context)` with interrupts off, on the window's canvas
// (clip: the whole client area). Nothing shows until present().
[[nodiscard]] Status paint(WindowHandle window, Painter painter, const void* context);

// Shows the canvas: copies all of it, or `rect` of it (client coordinates),
// to the front buffer and marks that part of the screen for the next frame.
[[nodiscard]] Status present(WindowHandle window);
[[nodiscard]] Status present_rect(WindowHandle window, const Rect& rect);

// The next event: kNoEvent when there is none (poll), or blocks until one
// comes (wait). wait_event() needs a thread other than thread 0.
[[nodiscard]] Status poll_event(WindowHandle window, Event& out);
[[nodiscard]] Status wait_event(WindowHandle window, Event& out);

// The canvas of a window that cannot be closed, for a kernel component that
// draws into it directly instead of through paint() (the terminal window),
// then calls present_rect() as for any window. The view is valid until the
// window is resized: draw only with interrupts off, and fetch it again in the
// window's ResizeHandler. kInvalidArgument for a closable window.
[[nodiscard]] Status canvas(WindowHandle window, Surface& out);

// ---- The desktop thread only --------------------------------------------------------

// Frees the memory of destroyed windows. Once per frame, before composing.
void reap();

// A press, release, movement or wheel turn of the mouse, in screen
// coordinates. m_pressed and m_released are the buttons that changed in this
// report; m_buttons is the state after it.
struct Pointer {
    Point m_position;
    uint8_t m_buttons = 0;
    uint8_t m_pressed = 0;
    uint8_t m_released = 0;
    int8_t m_wheel = 0;
    bool m_moved = false;
};

// Handles a pointer report that the desktop's own layers (start menu,
// taskbar) did not take: raising and focusing on a press, title buttons,
// moving by the title bar, resizing by the border (an outline shows the new
// frame until the button is released), maximizing by a double click on the
// title bar, and mouse events for the window under the pointer. True if a
// window took it.
bool handle_pointer(const Pointer& pointer);

// True while a press that started in a window holds the pointer: until every
// button is up, pointer reports go to handle_pointer() wherever the pointer is.
[[nodiscard]] bool has_capture();

// Forgets the hovered title button (the pointer left the windows).
void clear_hover();

// Sends a key to the focused window: its key handler or its event queue.
void deliver_key(const drivers::KeyEvent& event);

// Restores the window if minimized, raises it and gives it the focus.
void activate(WindowHandle window);
void minimize(WindowHandle window);
void toggle_maximize(WindowHandle window);
// Asks a closable window's owner to close it (a kClose event).
void request_close(WindowHandle window);
// Activates the bottom window of the stack: repeated, it visits every window.
void cycle_focus();
[[nodiscard]] WindowHandle focused();

// For the taskbar: the windows in creation order.
struct WindowSummary {
    WindowHandle m_handle = kNoWindow;
    char m_title[kMaxTitle + 1] = {};
    Icon m_icon = Icon::kApplication;
    bool m_focused = false;
    bool m_minimized = false;
};
[[nodiscard]] size_t list_windows(lib::Span<WindowSummary> out);

// How many windows are open (any thread).
[[nodiscard]] size_t open_window_count();

// Composition, per frame: prepare_frame() once (it takes a consistent copy of
// the window list), then for each dirty rectangle compose_windows() and,
// after the desktop's own layers, compose_overlay() (the resize outline).
void prepare_frame();
void compose_windows(Surface& target, const Rect& clip);
void compose_overlay(Surface& target, const Rect& clip);

}  // namespace valk::gfx::wm
