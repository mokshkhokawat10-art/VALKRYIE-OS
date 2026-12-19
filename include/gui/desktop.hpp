#pragma once

// The desktop session (ROADMAP 6.3, ARCHITECTURE.md §10): the wallpaper, the
// desktop icons, the taskbar with its start button, window buttons, system
// information and clock, the start menu, the terminal window that hosts the
// shell, and the desktop thread that ties input, the window manager and the
// compositor together.
//
// The desktop thread, once per frame:
//   1. frees destroyed windows (wm::reap());
//   2. takes every key and mouse report: global shortcuts and the start menu
//      first, then the taskbar, then the windows (wm::handle_pointer(),
//      wm::deliver_key()), then the desktop icons;
//   3. refreshes the clock and system information once a second, and blinks
//      the terminal window's text cursor while that window has the focus;
//   4. if anything is dirty, recomposes those rectangles bottom to top
//      (wallpaper and icons, windows, taskbar, start menu, resize outline,
//      pointer) in the back buffer and presents them (gui/display.hpp);
//   5. if that frame had input or drew anything, sleeps one timer tick (at
//      most 100 frames a second); otherwise it sleeps until input (wake(),
//      from the keyboard and mouse IRQs), a window change (any invalidate())
//      or the next timed change (clock, cursor blink), so an idle desktop
//      costs nothing (ROADMAP 7.2).
//
// Keyboard: Ctrl+Esc opens the start menu (arrows, Enter, Esc inside it),
// Alt+Tab cycles the windows, Alt+F4 asks the focused window to close; other
// keys go to the focused window. The desktop calls nothing above it: kmain
// passes in the applications to launch and the functions to reboot and power
// off, and where the terminal window's keys go (the shell's line input).

#include <stddef.h>
#include <stdint.h>

#include "console/console.hpp"
#include "drivers/framebuffer.hpp"
#include "drivers/ps2_keyboard.hpp"
#include "drivers/ps2_mouse.hpp"
#include "gui/color.hpp"
#include "gui/icons.hpp"
#include "gui/window_manager.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "process/scheduler.hpp"

namespace valk::gfx::desktop {

// An application the desktop can start, as a kernel thread running `m_entry`.
struct App {
    lib::StringView m_name;         // the thread's name
    lib::StringView m_label;        // in the start menu
    lib::StringView m_short_label;  // under the desktop icon (10 characters show)
    Icon m_icon = Icon::kApplication;
    sched::ThreadEntry m_entry = nullptr;
};

struct Config {
    drivers::ps2::Keyboard* m_keyboard = nullptr;  // nullptr: no keyboard input
    drivers::ps2::Mouse* m_mouse = nullptr;        // nullptr: keyboard only
    console::Console* m_console = nullptr;         // moved into the terminal window
    wm::KeyHandler m_terminal_keys = nullptr;      // keys typed into the terminal window
    void (*m_terminal_resized)() = nullptr;        // after the terminal window's text re-laid out
    void (*m_reboot)() = nullptr;
    void (*m_shutdown)() = nullptr;
    lib::Span<const App> m_apps;
};

enum class Status : uint8_t {
    kOk,
    kNoFramebuffer,     // the framebuffer driver is not ready
    kNoBackBuffer,      // no contiguous physical memory for the back buffer
    kNoTerminalWindow,  // the terminal window could not be created
};

[[nodiscard]] lib::StringView status_name(Status status);

// Builds the desktop on `framebuffer`: the back buffer, the window manager,
// and the terminal window, into which the console moves (the screen itself
// still shows the old console until the desktop thread draws its first frame).
// kmain, once, with interrupts off, before the scheduler runs.
[[nodiscard]] Status init(drivers::fb::Framebuffer& framebuffer, const Config& config);

[[nodiscard]] bool ready();

// Wakes the desktop thread for new input. Any context: kmain's keyboard and
// mouse IRQ handlers call it after the drivers' handlers. Nothing before init().
void wake();

// The desktop thread's entry; never returns once init() has succeeded.
void run(void* arg);

struct Info {
    int32_t m_width = 0;
    int32_t m_height = 0;
    uint64_t m_back_buffer_bytes = 0;
    size_t m_terminal_columns = 0;
    size_t m_terminal_rows = 0;
};

[[nodiscard]] Info info();

// The wallpaper presets (ROADMAP 9.8, the Settings application): 0 is the
// theme's own. set_wallpaper() may be called from any thread; the desktop
// thread redraws the work area at its next frame. False past the last.
inline constexpr uint32_t kWallpaperCount = 4;
[[nodiscard]] bool set_wallpaper(uint32_t index);
[[nodiscard]] uint32_t wallpaper();
[[nodiscard]] lib::StringView wallpaper_name(uint32_t index);  // empty past the last
[[nodiscard]] bool wallpaper_colors(uint32_t index, Color& top, Color& bottom);

}  // namespace valk::gfx::desktop
