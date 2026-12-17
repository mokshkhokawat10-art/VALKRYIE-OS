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
#include "sys/types.hpp"
#include "terminal/terminal.hpp"

namespace valk::services {

// What the console services work on. The keyboard is nullptr when there is
// none: the calls that read it then report kUnsupported.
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

// ---- Keyboard input (ROADMAP 5.2, 6.3, 9.7.4) ----------------------------------------
//
// One thread takes the key events from the keyboard driver and passes those meant
// for the terminal to deliver_key(): the desktop thread, for the keys typed while
// the terminal window has the focus, or, without the desktop, the "input" thread.
// deliver_key() looks at each key before any program does, so that Ctrl+C ends a
// program that never reads the keyboard; the others go into one queue. Who may
// take them from it is the process manager's to say (proc::foreground_pid()): the
// foreground program through the two calls below, the shell through
// sys::read_line() when there is none. Keys typed before anyone asks wait there,
// so each is read once, by whoever has the keyboard then.

// The IRQ1 handler to register in place of the driver's: runs the driver's
// handler (the keyboard in `context`), then wakes the input thread.
void keyboard_irq(void* context);

// Starts the "input" thread in process 0, for a kernel without the desktop. Once,
// after init(), before the shell starts. False without memory for it.
[[nodiscard]] bool start_input_thread();

// A key event for the terminal, from the desktop or the input thread; it has the
// shape of gfx::wm::KeyHandler. Ctrl+C with a program in the foreground ends that
// program and those it started (proc::terminate_tree(), kInterruptExitCode) and
// drops the keys typed before it, which were meant for the program. Otherwise the
// press of a key that types or moves something is queued; releases and modifier
// keys on their own are not. A full queue drops the key.
void deliver_key(const drivers::KeyEvent& event);

// For a ring-3 program's read() of the keyboard: up to buffer.size() bytes of the
// line the user edits on the terminal, its '\n' included. What does not fit
// is the program's next read(); it is lost if another program reads first. A
// `count` of 0 is the end of the input, Ctrl+D on an empty line. Blocks until the
// line is finished. kNotForeground, at once or while waiting, if the calling
// process does not have the keyboard.
[[nodiscard]] sys::Status read_program_line(lib::Span<char> buffer, size_t& count);

// For its read_key(): the next key, unechoed, waiting at most `timeout_ms`
// (kWaitForever: without end; 0: not at all). `pressed` is false if the time ran
// out. kNotForeground as above.
inline constexpr uint64_t kWaitForever = ~uint64_t{0};
[[nodiscard]] sys::Status read_program_key(uint64_t timeout_ms, drivers::KeyEvent& key,
                                           bool& pressed);

// The console's screen changed size (the terminal window, ROADMAP 7.2): the
// line being read is shown again for the new width, by the thread that reads
// it. Any context.
void console_resized();

}  // namespace valk::services
