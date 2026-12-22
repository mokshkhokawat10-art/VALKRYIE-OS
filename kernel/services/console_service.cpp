// The terminal I/O services of include/sys/console.hpp (ROADMAP 5.1, 5.2), the
// keyboard input of ring-3 programs (9.7.4, services/services.hpp), and the
// services' start-up.

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "console/console.hpp"
#include "core/assert.hpp"
#include "core/log.hpp"
#include "directories.hpp"
#include "drivers/keyboard.hpp"
#include "lib/bytes.hpp"
#include "lib/ring_buffer.hpp"
#include "network.hpp"
#include "open_files.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"
#include "services/services.hpp"
#include "sys/console.hpp"
#include "sys/fs.hpp"
#include "sys/process.hpp"
#include "time/timer.hpp"

namespace valk::services {

namespace {

constinit Devices devices;
constinit bool initialized = false;

// The input thread, waiting for bytes in the keyboard driver (without the desktop).
constinit sched::WaitQueue driver_waiters;

// The keys typed for the terminal, from deliver_key(). Several threads take from
// the queue, the shell's and the programs', and Ctrl+C empties it, so unlike the
// driver's it is used with interrupts off only.
constinit lib::RingBuffer<drivers::KeyEvent, 128> keys;

// Threads waiting for a key, or for the keyboard to become theirs.
constinit sched::WaitQueue input_waiters;

// The end of a line that a program's buffer had no room for, and the program it
// is for (kKernelPid: none). Interrupts off.
constinit char rest[sys::kMaxLine + 1] = {};
constinit size_t rest_size = 0;
constinit proc::ProcessId rest_owner = proc::kKernelPid;

// The console's screen changed size; the thread that edits a line tells the
// terminal, which it owns meanwhile (ROADMAP 7.2).
constinit bool resize_pending = false;

// The running pipeline's programs, for Ctrl+C (sys::set_interrupt_group(), ROADMAP
// 9.8). Interrupts off.
constinit proc::ProcessId interrupt_group[sys::kMaxInterruptGroup] = {};
constinit size_t interrupt_group_size = 0;

[[nodiscard]] bool take_resize() {
    const arch::InterruptGuard guard;
    const bool pending = resize_pending;
    resize_pending = false;
    return pending;
}

constexpr bool same_value(sys::Color a, console::Color b) {
    return static_cast<uint8_t>(a) == static_cast<uint8_t>(b);
}
static_assert(same_value(sys::Color::kBlue, console::Color::kBlue) &&
                  same_value(sys::Color::kLightGray, console::Color::kLightGray) &&
                  same_value(sys::Color::kWhite, console::Color::kWhite),
              "sys::Color mirrors console::Color");

[[nodiscard]] console::Color to_console(sys::Color color) {
    return static_cast<console::Color>(static_cast<uint8_t>(color) & 0x0F);
}

enum class Input : uint8_t {
    kKey,
    kResized,        // the screen changed size
    kTimedOut,
    kNotForeground,  // the keyboard is not the reader's, or no longer
};

// The next thing that happens for `reader`: the calling process, a ring-3
// program, or kKernelPid for the shell. The shell waits while a program has the
// keyboard; a program that does not have it is told so. `deadline` is an uptime in
// milliseconds. Interrupts are off from each check to the sleep, so nothing
// that happens in between is missed.
[[nodiscard]] Input next_input(proc::ProcessId reader, uint64_t deadline,
                               drivers::KeyEvent& key) {
    const arch::InterruptGuard guard;
    for (;;) {
        if (proc::foreground_pid() == reader) {
            if (resize_pending) {
                resize_pending = false;
                return Input::kResized;
            }
            if (keys.pop(key)) {
                return Input::kKey;
            }
        } else if (reader != proc::kKernelPid) {
            return Input::kNotForeground;
        }
        if (deadline == kWaitForever) {
            sched::wait(input_waiters);
            continue;
        }
        const uint64_t now = timer::uptime_ms();
        if (now >= deadline) {
            return Input::kTimedOut;
        }
        static_cast<void>(sched::wait_for(input_waiters, deadline - now));
    }
}

// Edits the line that the terminal has begun until it is finished: true, or false
// if the keyboard is not `reader`'s. The terminal writes to the console, which
// other threads and the log use too: each step runs with interrupts off, so their
// output never lands in the middle of an edit.
[[nodiscard]] bool edit_line(proc::ProcessId reader) {
    terminal::Terminal& terminal = *devices.m_terminal;
    drivers::KeyEvent key;
    for (;;) {
        const Input input = next_input(reader, kWaitForever, key);
        if (input == Input::kNotForeground) {
            return false;
        }
        const arch::InterruptGuard guard;
        if (input == Input::kResized) {
            terminal.screen_resized();
        } else if (terminal.handle_key(key)) {
            return true;
        }
    }
}

// Whether a key press is for whoever reads the terminal. Not a modifier or lock
// key on its own, which would end a program's "press any key", nor one without a
// name.
[[nodiscard]] constexpr bool is_typed(drivers::Key key) {
    return key > drivers::Key::kUnknown && key <= drivers::Key::kF12;
}
static_assert(is_typed(drivers::Key::kCharacter) && is_typed(drivers::Key::kEnter) &&
              !is_typed(drivers::Key::kLeftShift) && !is_typed(drivers::Key::kScrollLock));

// Ends the foreground program for a Ctrl+C, and what it started in the background:
// true if there was one. Its parent, the shell or another program, learns of it
// from wait() and has the keyboard again. Only ring-3 programs are ever in the
// foreground, so neither the shell nor the kernel can be ended.
[[nodiscard]] bool interrupt_foreground() {
    const arch::InterruptGuard guard;
    const proc::ProcessId pid = proc::foreground_pid();
    if (pid == proc::kKernelPid && interrupt_group_size == 0) {
        return false;
    }
    drivers::KeyEvent dropped;
    while (keys.pop(dropped)) {
    }
    // It is in the table: the guard has been held since the question.
    if (pid != proc::kKernelPid) {
        static_cast<void>(proc::terminate_tree(pid, proc::kInterruptExitCode));
    }
    // A pipeline's other programs (ROADMAP 9.8): not yet collected, so still
    // theirs; one that has ended already is left as it is.
    for (size_t i = 0; i < interrupt_group_size; ++i) {
        static_cast<void>(proc::terminate_tree(interrupt_group[i], proc::kInterruptExitCode));
    }
    interrupt_group_size = 0;
    // A line it was typing is nobody's now: not to be shown again below the ^C.
    devices.m_terminal->abandon();
    log::write("^C\n");
    return true;
}

// The log's output hook (ROADMAP 9.8): output from anyone else while a line is
// being edited, a background program's or a kernel message, takes the line off
// the screen first; once that output ends a row, the line comes back below it.
// Interrupts are off: the editing thread's steps cannot be in between.
void on_output(bool before, lib::StringView text) {
    terminal::Terminal& terminal = *devices.m_terminal;
    if (before) {
        terminal.hide();
    } else if (!text.empty() && text[text.size() - 1] == '\n') {
        terminal.show();
    }
}

// The "input" thread: what the desktop thread does for the keyboard, without one.
void run_input(void* /*arg*/) {
    for (;;) {
        drivers::KeyEvent event;
        while (devices.m_keyboard->poll(event)) {
            deliver_key(event);
        }
        const arch::InterruptGuard guard;
        if (!devices.m_keyboard->has_input()) {
            sched::wait(driver_waiters);
        }
    }
}

// The process manager's end hook. The foreground may have changed with the end, and
// a program that lost it may be waiting for keys: all readers look again.
void on_process_end(proc::ProcessId pid) {
    open_files::close_all(pid);  // ROADMAP 9.6
    directories::forget(pid);    // ROADMAP 9.8
    network::forget(pid);        // ROADMAP 12.10
    sched::wake_all(input_waiters);
}

// Its start hook (ROADMAP 9.8).
void on_process_start(proc::ProcessId parent, proc::ProcessId child) {
    directories::inherit(parent, child);
    open_files::inherit(parent, child);
}

}  // namespace

void init(const Devices& configuration) {
    VALK_ASSERT(!initialized, "services: init() called twice");
    VALK_ASSERT(configuration.m_console != nullptr && configuration.m_terminal != nullptr,
                "services: no console or terminal");
    devices = configuration;
    proc::set_end_hook(&on_process_end);
    proc::set_start_hook(&on_process_start);
    log::set_output_hook(&on_output);
    initialized = true;
}

bool ready() {
    return initialized;
}

void keyboard_irq(void* context) {
    drivers::ps2::Keyboard::irq_handler(context);
    sched::wake_all(driver_waiters);
}

bool start_input_thread() {
    VALK_ASSERT(initialized && devices.m_keyboard != nullptr, "services: no keyboard to read");
    sched::ThreadId id = 0;
    return sched::spawn("input", &run_input, nullptr, id);
}

void deliver_key(const drivers::KeyEvent& event) {
    if (!event.m_pressed || !is_typed(event.m_key)) {
        return;
    }
    const bool interrupt = event.has(drivers::kModifierCtrl) &&
                           (event.m_character == 'c' || event.m_character == 'C');
    if (interrupt && interrupt_foreground()) {
        return;
    }
    const arch::InterruptGuard guard;
    static_cast<void>(keys.push(event));
    sched::wake_all(input_waiters);
}

sys::Status read_program_line(lib::Span<char> buffer, size_t& count) {
    if (devices.m_keyboard == nullptr) {
        return sys::Status::kUnsupported;
    }
    const proc::ProcessId self = proc::current_pid();
    terminal::Terminal& terminal = *devices.m_terminal;
    count = 0;
    {
        const arch::InterruptGuard guard;
        if (proc::foreground_pid() != self) {
            return sys::Status::kNotForeground;
        }
        if (buffer.empty()) {
            return sys::Status::kOk;
        }
        if (rest_owner != self) {
            rest_size = 0;  // an earlier program's
        }
        if (rest_size == 0) {
            static_cast<void>(take_resize());  // the line is laid out anew
            terminal.begin_input();
        }
    }
    const bool unread = rest_owner == self && rest_size > 0;
    if (!unread && !edit_line(self)) {
        return sys::Status::kNotForeground;
    }
    const arch::InterruptGuard guard;
    if (!unread) {
        if (terminal.end_of_input()) {
            return sys::Status::kOk;  // count 0
        }
        const lib::StringView line = terminal.line();
        static_assert(terminal::LineEditor::kMaxLength < sizeof(rest), "a line and its end fit");
        for (size_t i = 0; i < line.size(); ++i) {
            rest[i] = line[i];
        }
        rest[line.size()] = '\n';
        rest_size = line.size() + 1;
        rest_owner = self;
    }
    count = rest_size < buffer.size() ? rest_size : buffer.size();
    for (size_t i = 0; i < count; ++i) {
        buffer[i] = rest[i];
    }
    rest_size -= count;
    for (size_t i = 0; i < rest_size; ++i) {
        rest[i] = rest[count + i];
    }
    return sys::Status::kOk;
}

sys::Status read_program_key(uint64_t timeout_ms, drivers::KeyEvent& key, bool& pressed) {
    if (devices.m_keyboard == nullptr) {
        return sys::Status::kUnsupported;
    }
    const uint64_t deadline =
        timeout_ms == kWaitForever ? kWaitForever : timer::uptime_ms() + timeout_ms;
    Input input = Input::kResized;
    while (input == Input::kResized) {  // nothing of a key reader's is on the screen
        input = next_input(proc::current_pid(), deadline, key);
    }
    if (input == Input::kNotForeground) {
        return sys::Status::kNotForeground;
    }
    pressed = input == Input::kKey;
    return sys::Status::kOk;
}

void console_resized() {
    const arch::InterruptGuard guard;
    resize_pending = true;
    sched::wake_all(input_waiters);
}

}  // namespace valk::services

namespace valk::sys {

namespace services = valk::services;

void write(lib::StringView text) {
    if (!is_redirected(Stream::kOutput)) {
        write_console(text);
        return;
    }
    size_t count = 0;
    static_cast<void>(write_output(text, count));
}

void write_console(lib::StringView text) {
    // One thread's text at a time: the console is not safe against a switch
    // in the middle of a write.
    const arch::InterruptGuard guard;
    log::write(text);
}

void set_color(Color foreground, Color background) {
    if (!services::ready()) {
        return;
    }
    const arch::InterruptGuard guard;
    services::devices.m_console->set_color(services::to_console(foreground),
                                           services::to_console(background));
}

void clear_screen() {
    if (!services::ready()) {
        return;
    }
    const arch::InterruptGuard guard;
    services::devices.m_console->clear();
}

void fresh_line() {
    if (!services::ready()) {
        return;
    }
    const arch::InterruptGuard guard;
    if (services::devices.m_console->cursor_column() != 0) {
        log::write("\n");
    }
}

size_t screen_columns() {
    return services::ready() ? services::devices.m_console->columns() : 0;
}

size_t screen_rows() {
    return services::ready() ? services::devices.m_console->rows() : 0;
}

Status read_line(lib::StringView prompt, lib::Span<char> buffer, size_t& length) {
    if (!services::ready()) {
        return Status::kNotReady;
    }
    if (services::devices.m_keyboard == nullptr) {
        return Status::kUnsupported;
    }
    if (buffer.size() < kMaxLine) {
        return Status::kInvalidArgument;
    }
    terminal::Terminal& terminal = *services::devices.m_terminal;
    {
        const arch::InterruptGuard guard;
        static_cast<void>(services::take_resize());  // begin_line() lays out anew
        terminal.begin_line(prompt);
    }
    if (!services::edit_line(proc::kKernelPid)) {
        return Status::kNotForeground;  // not for the kernel: it waits for its turn
    }
    const lib::StringView line = terminal.line();
    for (size_t i = 0; i < line.size(); ++i) {
        buffer[i] = line[i];
    }
    length = line.size();
    return Status::kOk;
}

void set_interrupt_group(lib::Span<const ProcessId> pids) {
    VALK_ASSERT(pids.size() <= kMaxInterruptGroup, "services: too large an interrupt group");
    const arch::InterruptGuard guard;
    for (size_t i = 0; i < pids.size(); ++i) {
        VALK_ASSERT(pids[i] != proc::kKernelPid, "services: the kernel in an interrupt group");
        services::interrupt_group[i] = pids[i];
    }
    services::interrupt_group_size = pids.size();
}

void clear_interrupt_group() {
    const arch::InterruptGuard guard;
    services::interrupt_group_size = 0;
}

}  // namespace valk::sys
