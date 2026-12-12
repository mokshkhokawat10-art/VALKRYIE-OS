// The terminal I/O services of include/sys/console.hpp (ROADMAP 5.1, 5.2),
// and the services' start-up.

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "console/console.hpp"
#include "core/assert.hpp"
#include "core/log.hpp"
#include "drivers/keyboard.hpp"
#include "lib/ring_buffer.hpp"
#include "process/scheduler.hpp"
#include "services/services.hpp"
#include "sys/console.hpp"

namespace valk::services {

namespace {

constinit Devices devices;
constinit bool initialized = false;

// Threads in sys::read_line() waiting for a key.
constinit sched::WaitQueue input_waiters;

// Keys typed into the desktop's terminal window (ROADMAP 6.3). Once
// route_keys() has run, read_line() reads these instead of the keyboard
// driver: the desktop thread owns the driver then and pushes the keys meant
// for the shell. One producer (the desktop thread), one consumer (the shell).
constinit lib::RingBuffer<drivers::KeyEvent, 128> routed_keys;
constinit bool keys_routed = false;

[[nodiscard]] bool key_waiting() {
    return keys_routed ? !routed_keys.empty() : devices.m_keyboard->has_input();
}

[[nodiscard]] bool next_key(drivers::KeyEvent& out) {
    return keys_routed ? routed_keys.pop(out) : devices.m_keyboard->poll(out);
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

// Sleeps until a key byte arrives. Interrupts are off for the check and the
// sleep starts atomically with it, so a byte that arrives in between still
// ends the sleep.
void wait_for_input() {
    arch::disable_interrupts();
    if (!key_waiting()) {
        if (sched::running()) {
            sched::wait(input_waiters);
        } else {
            arch::enable_interrupts_and_halt();
        }
    }
    arch::enable_interrupts();
}

}  // namespace

void init(const Devices& configuration) {
    VALK_ASSERT(!initialized, "services: init() called twice");
    VALK_ASSERT(configuration.m_console != nullptr && configuration.m_terminal != nullptr,
                "services: no console or terminal");
    devices = configuration;
    initialized = true;
}

bool ready() {
    return initialized;
}

void keyboard_irq(void* context) {
    drivers::ps2::Keyboard::irq_handler(context);
    sched::wake_all(input_waiters);
}

void route_keys() {
    const arch::InterruptGuard guard;
    keys_routed = true;
}

void deliver_key(const drivers::KeyEvent& event) {
    static_cast<void>(routed_keys.push(event));
    sched::wake_all(input_waiters);
}

}  // namespace valk::services

namespace valk::sys {

namespace services = valk::services;

void write(lib::StringView text) {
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
    terminal.begin_line(prompt);
    drivers::KeyEvent event;
    for (;;) {
        services::wait_for_input();
        while (services::next_key(event)) {
            if (terminal.handle_key(event)) {
                const lib::StringView line = terminal.line();
                for (size_t i = 0; i < line.size(); ++i) {
                    buffer[i] = line[i];
                }
                length = line.size();
                return Status::kOk;
            }
        }
    }
}

}  // namespace valk::sys
