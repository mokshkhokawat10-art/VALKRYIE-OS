#pragma once

// The kernel side of the system service API (ROADMAP 5.1, ARCHITECTURE.md §9):
// kernel/services/ implements every function of include/sys/ on top of the
// kernel's subsystems: the console, the terminal and the keyboard, the PMM and
// the heap, the timer, the RTC, the VFS and the scheduler. This header is for
// the kernel (kmain) only; services such as the shell see include/sys/.

#include "console/console.hpp"
#include "drivers/keyboard.hpp"
#include "drivers/ps2_keyboard.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "process/scheduler.hpp"
#include "terminal/terminal.hpp"

namespace valk::services {

// What the console services work on. The keyboard is nullptr when there is
// none: sys::read_line() then reports kUnsupported.
struct Devices {
    console::Console* m_console = nullptr;
    terminal::Terminal* m_terminal = nullptr;
    drivers::ps2::Keyboard* m_keyboard = nullptr;
};

// Starts the services. Once, after the VFS is mounted and sched::init().
void init(const Devices& devices);

// A program that sys::start_program() starts by name, as a kernel thread
// (ROADMAP 7.1): the shell's `run`. The desktop's start menu lists the same
// applications (kmain gives it their labels and icons).
struct Program {
    lib::StringView m_name;
    lib::StringView m_description;
    sched::ThreadEntry m_entry = nullptr;
    bool m_graphical = false;  // needs the desktop
};

// The programs, from kmain: once, before the shell starts. The table must
// stay valid for good (a constexpr array).
void register_programs(lib::Span<const Program> programs);
[[nodiscard]] lib::Span<const Program> programs();

[[nodiscard]] bool ready();

// The IRQ1 handler to register in place of the driver's: runs the driver's
// handler (the keyboard in `context`), then wakes the threads waiting in
// sys::read_line().
void keyboard_irq(void* context);

// From now on sys::read_line() takes its keys from deliver_key() instead of
// the keyboard driver, which the desktop thread reads (ROADMAP 6.3). Once,
// before the shell starts.
void route_keys();

// A key typed into the desktop's terminal window: queued for
// sys::read_line(), whose waiters it wakes. The desktop thread only; it has
// the shape of gfx::wm::KeyHandler. A full queue drops the key.
void deliver_key(const drivers::KeyEvent& event);

// The console's screen changed size (the terminal window, ROADMAP 7.2): the
// line being read is shown again for the new width, by the thread in
// sys::read_line(). Any context.
void console_resized();

}  // namespace valk::services
