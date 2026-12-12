// PS/2 mouse driver (ROADMAP 6.6, ARCHITECTURE.md §7).

#include "drivers/ps2_mouse.hpp"

#include <stdint.h>

#include "arch/x86/io.hpp"
#include "i8042.hpp"

namespace valk::drivers::ps2 {

using namespace i8042;

namespace {

// Commands to the mouse, each sent through kCommandWritePort2.
constexpr uint8_t kMouseSetDefaults = 0xF6;
constexpr uint8_t kMouseEnableReporting = 0xF4;
constexpr uint8_t kMouseDisableReporting = 0xF5;
constexpr uint8_t kMouseSetSampleRate = 0xF3;
constexpr uint8_t kMouseGetId = 0xF2;
constexpr uint8_t kMouseIdWheel = 0x03;  // IntelliMouse: 4-byte packets
constexpr int kMaxResends = 3;

// One byte to the mouse; true once it answers ACK. Resend requests repeat it.
[[nodiscard]] bool send_to_mouse(uint8_t value) {
    for (int attempt = 0; attempt < kMaxResends; ++attempt) {
        uint8_t reply = 0;
        if (!send_command(kCommandWritePort2) || !write_data(value) || !read_port2_data(reply)) {
            return false;
        }
        if (reply == kDeviceAck) {
            return true;
        }
        if (reply != kDeviceResend) {
            return false;
        }
    }
    return false;
}

[[nodiscard]] bool set_sample_rate(uint8_t rate) {
    return send_to_mouse(kMouseSetSampleRate) && send_to_mouse(rate);
}

// The IntelliMouse handshake: sample rates 200, 100, 80 in a row switch a
// wheel mouse to ID 3 and 4-byte packets; a plain mouse keeps ID 0.
[[nodiscard]] bool enable_wheel() {
    if (!set_sample_rate(200) || !set_sample_rate(100) || !set_sample_rate(80)) {
        return false;
    }
    uint8_t id = 0;
    return send_to_mouse(kMouseGetId) && read_port2_data(id) && id == kMouseIdWheel;
}

// Port 2 off again, its clock stopped and its interrupt masked, after a
// failed set-up: what the keyboard driver leaves.
void turn_off_port2() {
    static_cast<void>(send_command(kCommandDisablePort2));
    uint8_t config = 0;
    if (read_config(config)) {
        config = static_cast<uint8_t>((config | kConfigPort2ClockOff) & ~kConfigPort2Interrupt);
        static_cast<void>(write_config(config));
    }
    drain_output();
}

}  // namespace

lib::StringView status_name(MouseStatus status) {
    switch (status) {
    case MouseStatus::kOk:
        return "ok";
    case MouseStatus::kNoController:
        return "no PS/2 controller";
    case MouseStatus::kControllerTimeout:
        return "PS/2 controller timeout";
    case MouseStatus::kNoSecondPort:
        return "PS/2 port 2 test failed";
    case MouseStatus::kNoMouse:
        return "no mouse on PS/2 port 2";
    }
    return "unknown status";
}

MouseStatus Mouse::init() {
    if (arch::inb(kStatusPort) == 0xFF) {
        return MouseStatus::kNoController;
    }
    // The port's interface test, then the port on.
    uint8_t reply = 0;
    if (!send_command(kCommandTestPort2) || !read_data(reply)) {
        return MouseStatus::kControllerTimeout;
    }
    if (reply != kPortTestPassed) {
        return MouseStatus::kNoSecondPort;
    }
    if (!send_command(kCommandEnablePort2)) {
        return MouseStatus::kControllerTimeout;
    }
    drain_output();

    // The mouse: defaults (no reporting, 100 samples/s), wheel mode if it has
    // one, our rate, then reporting on.
    if (!send_to_mouse(kMouseSetDefaults)) {
        turn_off_port2();
        return MouseStatus::kNoMouse;
    }
    m_decoder.set_wheel(enable_wheel());
    if (!set_sample_rate(kSampleRate) || !send_to_mouse(kMouseEnableReporting)) {
        static_cast<void>(send_to_mouse(kMouseDisableReporting));
        turn_off_port2();
        return MouseStatus::kNoMouse;
    }

    // Port 2's clock and interrupt on; the keyboard's settings stay.
    uint8_t config = 0;
    if (!read_config(config)) {
        turn_off_port2();
        return MouseStatus::kControllerTimeout;
    }
    config = static_cast<uint8_t>((config | kConfigPort2Interrupt) & ~kConfigPort2ClockOff);
    if (!write_config(config)) {
        turn_off_port2();
        return MouseStatus::kControllerTimeout;
    }
    return MouseStatus::kOk;
}

void Mouse::irq_handler(void* mouse) {
    static_cast<Mouse*>(mouse)->handle_irq();
}

void Mouse::handle_irq() {
    const uint8_t status = arch::inb(kStatusPort);
    if ((status & kStatusOutputFull) == 0 || (status & kStatusAuxData) == 0) {
        return;  // nothing, or a key byte: the IRQ1 handler takes that
    }
    static_cast<void>(m_bytes.push(arch::inb(kDataPort)));
}

bool Mouse::poll(MouseEvent& out) {
    uint8_t byte = 0;
    while (m_bytes.pop(byte)) {
        if (m_decoder.feed(byte, out)) {
            return true;
        }
    }
    return false;
}

}  // namespace valk::drivers::ps2
