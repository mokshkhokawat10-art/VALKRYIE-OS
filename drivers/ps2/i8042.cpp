// The 8042 PS/2 controller's port protocol, shared by the keyboard and mouse
// drivers (drivers/ps2/i8042.hpp).

#include "i8042.hpp"

#include <stdint.h>

#include "arch/x86/io.hpp"

namespace valk::drivers::ps2::i8042 {

namespace {

// Stale bytes drained at most, so that a stuck "output full" cannot hang.
constexpr int kMaxStaleBytes = 16;

}  // namespace

bool wait_until_writable() {
    for (uint32_t i = 0; i < kMaxPolls; ++i) {
        if ((arch::inb(kStatusPort) & kStatusInputFull) == 0) {
            return true;
        }
    }
    return false;
}

bool wait_until_readable() {
    for (uint32_t i = 0; i < kMaxPolls; ++i) {
        if ((arch::inb(kStatusPort) & kStatusOutputFull) != 0) {
            return true;
        }
    }
    return false;
}

bool send_command(uint8_t command) {
    if (!wait_until_writable()) {
        return false;
    }
    arch::outb(kCommandPort, command);
    return true;
}

bool write_data(uint8_t value) {
    if (!wait_until_writable()) {
        return false;
    }
    arch::outb(kDataPort, value);
    return true;
}

bool read_data(uint8_t& value) {
    if (!wait_until_readable()) {
        return false;
    }
    value = arch::inb(kDataPort);
    return true;
}

bool read_port2_data(uint8_t& value) {
    for (uint32_t i = 0; i < kMaxPolls; ++i) {
        const uint8_t status = arch::inb(kStatusPort);
        if ((status & kStatusOutputFull) == 0) {
            continue;
        }
        const uint8_t byte = arch::inb(kDataPort);
        if ((status & kStatusAuxData) != 0) {
            value = byte;
            return true;
        }
        // A key byte during the mouse's set-up: dropped.
    }
    return false;
}

bool read_config(uint8_t& config) {
    return send_command(kCommandReadConfig) && read_data(config);
}

bool write_config(uint8_t config) {
    return send_command(kCommandWriteConfig) && write_data(config);
}

void drain_output() {
    for (int i = 0; i < kMaxStaleBytes && (arch::inb(kStatusPort) & kStatusOutputFull) != 0; ++i) {
        static_cast<void>(arch::inb(kDataPort));
    }
}

}  // namespace valk::drivers::ps2::i8042
