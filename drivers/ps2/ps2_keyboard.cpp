#include "drivers/ps2_keyboard.hpp"

#include <stdint.h>

#include "arch/x86/io.hpp"
#include "i8042.hpp"

namespace valk::drivers::ps2 {

// The controller's ports, commands and bounded waits are shared with the
// mouse driver (ROADMAP 6.6): i8042.hpp.
using namespace i8042;

namespace {

// Commands to the keyboard itself, through the data port, and its replies.
constexpr uint8_t kKeyboardEnableScanning = 0xF4;
constexpr uint8_t kKeyboardAck = kDeviceAck;
constexpr uint8_t kKeyboardResend = kDeviceResend;
constexpr int kMaxResends = 3;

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
    if ((status & kStatusAuxData) != 0) {
        // A mouse byte (ROADMAP 6.6): left for the IRQ12 handler, which the
        // controller has raised for it. Port 2 is off unless the mouse driver
        // runs, so no such byte waits otherwise.
        return;
    }
    const uint8_t byte = arch::inb(kDataPort);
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
