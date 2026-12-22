#pragma once

// Graphical services (ROADMAP 6.7, ARCHITECTURE.md §9, §10): windows for system
// services and applications in userspace/. A window is a handle; its owner
// draws into it with the calls below (client coordinates, clipped to the
// client area), then present() shows what it drew. Input and window changes
// arrive as events, one queue per window.
//
// Like the rest of include/sys/, the calls have the shape of future system
// calls: plain data in and out, a Status. kUnsupported means there is no
// desktop (text mode).

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"
#include "sys/types.hpp"

namespace valk::sys::gui {

using Window = uint32_t;  // 0 is no window
inline constexpr Window kNoWindow = 0;

// 0x00RRGGBB.
using Color = uint32_t;

[[nodiscard]] constexpr Color rgb(uint8_t red, uint8_t green, uint8_t blue) {
    return (Color{red} << 16) | (Color{green} << 8) | Color{blue};
}

// The font's cell, for laying out text.
inline constexpr int32_t kGlyphWidth = 8;
inline constexpr int32_t kGlyphHeight = 16;

// WindowSpec::m_flags.
inline constexpr uint32_t kClosable = 1u << 0;
inline constexpr uint32_t kMinimizable = 1u << 1;
inline constexpr uint32_t kResizable = 1u << 2;  // and maximizable

inline constexpr int32_t kAutoPosition = INT32_MIN;
inline constexpr size_t kMaxTitle = 47;

// The desktop's icons, for draw_icon() and a window's title bar.
enum class Icon : uint8_t {
    kApplication,
    kTerminal,
    kMonitor,
    kAbout,
    kPower,
    kReboot,
    kLogo,
    kFolder,  // ROADMAP 9.8
    kFile,
    kSettings,
    kSystemInfo,
    kApplications,
    // ROADMAP 10.10: the Device Manager.
    kHardware,
    // ROADMAP 12.11: the Network Manager.
    kNetwork,
};

struct WindowSpec {
    char m_title[kMaxTitle + 1] = {};
    int32_t m_x = kAutoPosition;  // the frame's top left corner on the screen
    int32_t m_y = kAutoPosition;
    int32_t m_width = 0;          // the client area
    int32_t m_height = 0;
    uint32_t m_flags = kClosable | kMinimizable;
    Color m_background = rgb(0x17, 0x1C, 0x26);
    Icon m_icon = Icon::kApplication;
};

struct Rect {
    int32_t m_x = 0;
    int32_t m_y = 0;
    int32_t m_width = 0;
    int32_t m_height = 0;
};

// Keys, in the same order as the kernel's (drivers::Key).
enum class Key : uint8_t {
    kUnknown,
    kCharacter,
    kEnter,
    kBackspace,
    kTab,
    kEscape,
    kUp,
    kDown,
    kLeft,
    kRight,
    kHome,
    kEnd,
    kPageUp,
    kPageDown,
    kInsert,
    kDelete,
    kF1,
    kF2,
    kF3,
    kF4,
    kF5,
    kF6,
    kF7,
    kF8,
    kF9,
    kF10,
    kF11,
    kF12,
    kLeftShift,
    kRightShift,
    kLeftCtrl,
    kRightCtrl,
    kLeftAlt,
    kRightAlt,
    kCapsLock,
    kNumLock,
    kScrollLock,
};

inline constexpr uint8_t kModifierShift = 1u << 0;
inline constexpr uint8_t kModifierCtrl = 1u << 1;
inline constexpr uint8_t kModifierAlt = 1u << 2;

inline constexpr uint8_t kButtonLeft = 1u << 0;
inline constexpr uint8_t kButtonRight = 1u << 1;
inline constexpr uint8_t kButtonMiddle = 1u << 2;

enum class EventType : uint8_t {
    kNone,
    kKey,         // m_key, m_character, m_pressed, m_modifiers
    kMouseMove,   // m_x, m_y, m_buttons
    kMouseDown,   // m_x, m_y, m_button, m_buttons
    kMouseUp,     // m_x, m_y, m_button, m_buttons
    kMouseWheel,  // m_x, m_y, m_wheel
    kResize,      // m_width, m_height: the new client size; redraw everything
    kClose,       // the user asked to close the window
    kFocusIn,
    kFocusOut,
};

struct Event {
    EventType m_type = EventType::kNone;
    Key m_key = Key::kUnknown;
    char m_character = 0;  // for Key::kCharacter
    bool m_pressed = false;
    uint8_t m_modifiers = 0;
    int32_t m_x = 0;  // mouse events: client coordinates
    int32_t m_y = 0;
    uint8_t m_buttons = 0;
    uint8_t m_button = 0;
    int8_t m_wheel = 0;  // positive: towards the user
    int32_t m_width = 0;
    int32_t m_height = 0;
};

// Whether the desktop runs, so that windows can be created.
[[nodiscard]] bool available();

// A window on top, with the focus. The calling thread owns it: the window
// closes when the thread ends (ROADMAP 7.2). kInvalidArgument for a size outside 1 to
// the screen's size; kTooManyHandles when the desktop has no window left;
// kNoMemory without memory for its buffers.
[[nodiscard]] Status create_window(const WindowSpec& spec, Window& out);
[[nodiscard]] Status destroy_window(Window window);
[[nodiscard]] Status set_title(Window window, lib::StringView title);
[[nodiscard]] Status client_size(Window window, int32_t& width, int32_t& height);

// Drawing, in client coordinates, clipped to the client area. Nothing shows
// until present().
[[nodiscard]] Status fill_rect(Window window, const Rect& rect, Color color);
[[nodiscard]] Status draw_rect(Window window, const Rect& rect, Color color);
[[nodiscard]] Status draw_line(Window window, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                               Color color);
// One line of text, its top left corner at (x, y); each font pixel a
// `scale` x `scale` square. The background shows through.
[[nodiscard]] Status draw_text(Window window, int32_t x, int32_t y, lib::StringView text,
                               Color color, int32_t scale = 1);
[[nodiscard]] Status draw_icon(Window window, Icon icon, int32_t x, int32_t y, int32_t size);

// Shows what was drawn.
[[nodiscard]] Status present(Window window);

// The next event: kNotFound when the queue is empty (poll), or waits for one
// (wait). kBadHandle once the window is gone.
[[nodiscard]] Status poll_event(Window window, Event& out);
[[nodiscard]] Status wait_event(Window window, Event& out);

// ---- The desktop itself (ROADMAP 9.8: System Information, Settings) -------------------

// The screen's size in pixels. kUnsupported without the desktop.
[[nodiscard]] Status screen_size(int32_t& width, int32_t& height);

// The wallpaper: one of kWallpaperCount presets, by number, 0 the default. The
// desktop redraws with it at its next frame. kInvalidArgument past the last,
// kUnsupported without the desktop. Not kept across a restart.
inline constexpr uint32_t kWallpaperCount = 4;
[[nodiscard]] Status set_wallpaper(uint32_t index);
[[nodiscard]] uint32_t wallpaper();
// A preset's name ("Ocean", ...); empty past the last.
[[nodiscard]] lib::StringView wallpaper_name(uint32_t index);
// A preset's two gradient colours, top and bottom, for a preview.
[[nodiscard]] Status wallpaper_colors(uint32_t index, Color& top, Color& bottom);

}  // namespace valk::sys::gui
