#include "drivers/ps2_keyboard.hpp"

#include <stdint.h>

#include "arch/x86/io.hpp"

namespace valk::drivers::ps2 {

namespace {

// The 8042 controller: data at 0x60; status (read) and commands (write) at 0x64.
constexpr uint16_t kDataPort = 0x60;
constexpr uint16_t kStatusPort = 0x64;
constexpr uint16_t kCommandPort = 0x64;

constexpr uint8_t kStatusOutputFull = 0x01;  // a byte waits at kDataPort
constexpr uint8_t kStatusInputFull = 0x02;   // the controller has not taken the last write
constexpr uint8_t kStatusAuxData = 0x20;     // the waiting byte is from the second port

constexpr uint8_t kCommandReadConfig = 0x20;
constexpr uint8_t kCommandWriteConfig = 0x60;
constexpr uint8_t kCommandDisablePort2 = 0xA7;
constexpr uint8_t kCommandSelfTest = 0xAA;
constexpr uint8_t kCommandTestPort1 = 0xAB;
constexpr uint8_t kCommandDisablePort1 = 0xAD;
constexpr uint8_t kCommandEnablePort1 = 0xAE;

constexpr uint8_t kSelfTestPassed = 0x55;
constexpr uint8_t kPortTestPassed = 0x00;

// The controller configuration byte.
constexpr uint8_t kConfigPort1Interrupt = 0x01;
constexpr uint8_t kConfigPort2Interrupt = 0x02;
constexpr uint8_t kConfigPort1ClockOff = 0x10;
constexpr uint8_t kConfigPort2ClockOff = 0x20;
constexpr uint8_t kConfigTranslation = 0x40;  // set 2 from the keyboard becomes set 1

// Commands to the keyboard itself, through the data port, and its replies.
constexpr uint8_t kKeyboardEnableScanning = 0xF4;
constexpr uint8_t kKeyboardAck = 0xFA;
constexpr uint8_t kKeyboardResend = 0xFE;
constexpr int kMaxResends = 3;

// Status reads before a wait gives up: about 0.1 s on real hardware.
constexpr uint32_t kMaxPolls = 100000;
// Stale bytes drained at most, so that a stuck "output full" cannot hang init().
constexpr int kMaxStaleBytes = 16;

[[nodiscard]] bool wait_until_writable() {
    for (uint32_t i = 0; i < kMaxPolls; ++i) {
        if ((arch::inb(kStatusPort) & kStatusInputFull) == 0) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool wait_until_readable() {
    for (uint32_t i = 0; i < kMaxPolls; ++i) {
        if ((arch::inb(kStatusPort) & kStatusOutputFull) != 0) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool send_command(uint8_t command) {
    if (!wait_until_writable()) {
        return false;
    }
    arch::outb(kCommandPort, command);
    return true;
}

[[nodiscard]] bool write_data(uint8_t value) {
    if (!wait_until_writable()) {
        return false;
    }
    arch::outb(kDataPort, value);
    return true;
}

[[nodiscard]] bool read_data(uint8_t& value) {
    if (!wait_until_readable()) {
        return false;
    }
    value = arch::inb(kDataPort);
    return true;
}

[[nodiscard]] bool write_config(uint8_t config) {
    return send_command(kCommandWriteConfig) && write_data(config);
}

void drain_output() {
    for (int i = 0; i < kMaxStaleBytes && (arch::inb(kStatusPort) & kStatusOutputFull) != 0; ++i) {
        static_cast<void>(arch::inb(kDataPort));
    }
}

// Sends a command byte to the keyboard; true once it answers ACK. A resend
// request repeats it, a few times.
[[nodiscard]] bool send_to_keyboard(uint8_t command) {
    for (int attempt = 0; attempt < kMaxResends; ++attempt) {
        uint8_t reply = 0;
        if (!write_data(command) || !read_data(reply)) {
            return false;
        }
        if (reply == kKeyboardAck) {
            return true;
        }
        if (reply != kKeyboardResend) {
            return false;
        }
    }
    return false;
}

}  // namespace

lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kNoController:
        return "no PS/2 controller";
    case Status::kControllerTimeout:
        return "PS/2 controller timeout";
    case Status::kSelfTestFailed:
        return "PS/2 controller self-test failed";
    case Status::kPortTestFailed:
        return "PS/2 port 1 test failed";
    case Status::kNoKeyboard:
        return "no keyboard on PS/2 port 1";
    }
    return "unknown status";
}

Status Keyboard::init() {
    if (arch::inb(kStatusPort) == 0xFF) {
        return Status::kNoController;
    }

    // Both ports off, so that no device byte mixes with the controller's replies.
    if (!send_command(kCommandDisablePort1) || !send_command(kCommandDisablePort2)) {
        return Status::kControllerTimeout;
    }
    drain_output();

    uint8_t config = 0;
    if (!send_command(kCommandReadConfig) || !read_data(config)) {
        return Status::kControllerTimeout;
    }
    config = static_cast<uint8_t>(config & ~(kConfigPort1Interrupt | kConfigPort2Interrupt));
    if (!write_config(config)) {
        return Status::kControllerTimeout;
    }

    uint8_t reply = 0;
    if (!send_command(kCommandSelfTest) || !read_data(reply)) {
        return Status::kControllerTimeout;
    }
    if (reply != kSelfTestPassed) {
        return Status::kSelfTestFailed;
    }
    // Some controllers reset their configuration during the self-test.
    if (!write_config(config)) {
        return Status::kControllerTimeout;
    }

    if (!send_command(kCommandTestPort1) || !read_data(reply)) {
        return Status::kControllerTimeout;
    }
    if (reply != kPortTestPassed) {
        return Status::kPortTestFailed;
    }

    if (!send_command(kCommandEnablePort1)) {
        return Status::kControllerTimeout;
    }
    if (!send_to_keyboard(kKeyboardEnableScanning)) {
        return Status::kNoKeyboard;
    }

    // Port 1: clock on, interrupt on, translation on. Port 2: clock and
    // interrupt off until the mouse driver (ROADMAP 6.6).
    config = static_cast<uint8_t>((config | kConfigPort1Interrupt | kConfigTranslation |
                                   kConfigPort2ClockOff) &
                                  ~(kConfigPort1ClockOff | kConfigPort2Interrupt));
    if (!write_config(config)) {
        return Status::kControllerTimeout;
    }
    drain_output();
    return Status::kOk;
}

void Keyboard::irq_handler(void* keyboard) {
    static_cast<Keyboard*>(keyboard)->handle_irq();
}

void Keyboard::handle_irq() {
    const uint8_t status = arch::inb(kStatusPort);
    if ((status & kStatusOutputFull) == 0) {
        return;  // nothing to read: the byte was taken already
    }
    const uint8_t byte = arch::inb(kDataPort);
    if ((status & kStatusAuxData) != 0) {
        return;  // from the second port, which is off: not a key
    }
    static_cast<void>(m_bytes.push(byte));  // a full queue counts the drop
}

bool Keyboard::poll(KeyEvent& out) {
    uint8_t byte = 0;
    while (m_bytes.pop(byte)) {
        if (m_decoder.feed(byte, out)) {
            return true;
        }
    }
    return false;
}

}  // namespace valk::drivers::ps2
