#include "core/log.hpp"

#include "drivers/uart16550.hpp"
#include "lib/format.hpp"

namespace valk::log {

namespace {

enum class State : uint8_t {
    kOff,      // before init(), or no UART: output is dropped
    kReady,
    kFaulted,  // the UART stopped taking bytes: output is dropped from then on
};

constinit drivers::Uart16550 com1{drivers::kCom1Port};
constinit State state = State::kOff;
constinit bool at_line_start = true;

// Drops all text until attach_vga() initializes it.
constinit drivers::vga::TextDisplay vga;

// One byte to COM1.
void put(char c) {
    if (state != State::kReady) {
        return;
    }
    // One timeout marks the port faulted, so a dead UART costs one bounded
    // wait, not one per byte.
    if (!com1.write_byte(static_cast<uint8_t>(c))) {
        state = State::kFaulted;
    }
}

}  // namespace

bool init() {
    state = com1.init() ? State::kReady : State::kOff;
    at_line_start = true;
    return state == State::kReady;
}

void attach_vga(volatile drivers::vga::TextBuffer& buffer) {
    vga.init(buffer);
}

void set_vga_color(drivers::vga::Color fg, drivers::vga::Color bg) {
    vga.set_color(fg, bg);
}

void write(lib::StringView text) {
    for (const char c : text) {
        if (c == '\n') {
            put('\r');
        }
        put(c);
        at_line_start = c == '\n';
    }
    vga.write(text);
}

void write_hex(uint64_t value, size_t min_digits) {
    char digits[lib::kMaxHexDigits];
    write("0x");
    write(lib::format_hex(value, min_digits, digits));
}

void write_dec(uint64_t value) {
    char digits[lib::kMaxDecDigits];
    write(lib::format_dec(value, digits));
}

void ensure_line_start() {
    if (!at_line_start) {
        write("\n");
    }
}

void flush() {
    if (state == State::kReady && !com1.flush()) {
        state = State::kFaulted;
    }
}

}  // namespace valk::log
