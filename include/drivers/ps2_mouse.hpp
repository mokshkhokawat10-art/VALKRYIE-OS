#pragma once

// PS/2 mouse on the 8042 controller's second port, IRQ12 (ROADMAP 6.6,
// ARCHITECTURE.md §7). Two layers, like the keyboard driver:
// - MousePacketDecoder: bytes to movement reports. Standard 3-byte packets, or
//   4-byte IntelliMouse packets with a wheel. constexpr logic, no hardware.
// - Mouse: the driver. init() enables the second port and the mouse's data
//   reporting; the IRQ handler only queues the byte; poll(), in normal kernel
//   code, decodes the queue into MouseEvents.
//
// Packet byte 0: bit 0 left, 1 right, 2 middle, 3 always set, 4 X sign, 5 Y
// sign, 6 X overflow, 7 Y overflow. Bytes 1 and 2: X and Y movement, the low
// 8 bits of 9-bit two's complement numbers. Byte 3 (IntelliMouse): the wheel,
// a 4-bit two's complement number.

#include <stddef.h>
#include <stdint.h>

#include "drivers/mouse.hpp"
#include "lib/ring_buffer.hpp"
#include "lib/string_view.hpp"

namespace valk::drivers::ps2 {

class MousePacketDecoder {
public:
    constexpr MousePacketDecoder() = default;

    // 4-byte packets with a wheel byte instead of 3-byte ones.
    constexpr void set_wheel(bool wheel) {
        m_wheel = wheel;
        m_index = 0;
    }
    [[nodiscard]] constexpr bool wheel() const { return m_wheel; }

    // Feeds one byte. True, with `out` set, when it completes a packet. A
    // first byte without bit 3 is dropped, which brings a stream that lost a
    // byte back in step. An overflowing axis reports no movement.
    [[nodiscard]] constexpr bool feed(uint8_t byte, MouseEvent& out) {
        if (m_index == 0 && (byte & kAlwaysOne) == 0) {
            return false;
        }
        m_bytes[m_index++] = byte;
        const uint8_t packet_size = m_wheel ? 4 : 3;
        if (m_index < packet_size) {
            return false;
        }
        m_index = 0;

        const uint8_t flags = m_bytes[0];
        int32_t dx = m_bytes[1];
        int32_t dy = m_bytes[2];
        if ((flags & kXSign) != 0) {
            dx -= 256;
        }
        if ((flags & kYSign) != 0) {
            dy -= 256;
        }
        if ((flags & kXOverflow) != 0) {
            dx = 0;
        }
        if ((flags & kYOverflow) != 0) {
            dy = 0;
        }
        MouseEvent event;
        event.m_dx = static_cast<int16_t>(dx);
        event.m_dy = static_cast<int16_t>(-dy);  // PS/2 counts upwards
        event.m_buttons = static_cast<uint8_t>(flags & (kMouseLeft | kMouseRight | kMouseMiddle));
        if (m_wheel) {
            int32_t z = m_bytes[3] & 0x0F;
            if ((z & 0x08) != 0) {
                z -= 16;
            }
            event.m_wheel = static_cast<int8_t>(z);
        }
        out = event;
        return true;
    }

private:
    static constexpr uint8_t kAlwaysOne = 0x08;
    static constexpr uint8_t kXSign = 0x10;
    static constexpr uint8_t kYSign = 0x20;
    static constexpr uint8_t kXOverflow = 0x40;
    static constexpr uint8_t kYOverflow = 0x80;

    uint8_t m_bytes[4] = {};
    uint8_t m_index = 0;
    bool m_wheel = false;
};

enum class MouseStatus : uint8_t {
    kOk,
    kNoController,       // the status port reads 0xFF: no 8042
    kControllerTimeout,  // the controller stopped taking or giving bytes
    kNoSecondPort,       // the second port's interface test failed
    kNoMouse,            // no ACK from a device on the second port
};

[[nodiscard]] lib::StringView status_name(MouseStatus status);

class Mouse {
public:
    // Raw bytes waiting for poll(): about 170 packets.
    static constexpr size_t kQueueSize = 512;
    static constexpr uint8_t kSampleRate = 100;  // reports per second at most

    constexpr Mouse() = default;

    Mouse(const Mouse&) = delete;
    Mouse& operator=(const Mouse&) = delete;

    // After the keyboard driver's init(), with interrupts off and IRQ12
    // masked: enables the second port and its interrupt, resets the mouse to
    // its defaults, switches it to IntelliMouse wheel packets when it has a
    // wheel, sets kSampleRate and enables data reporting. The caller registers
    // irq_handler() and unmasks IRQ12 after. On failure the second port is
    // turned off again. Every wait is bounded.
    [[nodiscard]] MouseStatus init();

    // The IRQ12 handler, for irq::register_handler() with the Mouse as the
    // context: reads the byte and queues it. A full queue drops it.
    static void irq_handler(void* mouse);

    // Decodes queued bytes until one completes a report. False when the queue
    // runs out first. Normal kernel code only, one caller.
    [[nodiscard]] bool poll(MouseEvent& out);

    // Whether bytes wait for poll(). Any context.
    [[nodiscard]] bool has_input() const { return !m_bytes.empty(); }

    [[nodiscard]] bool has_wheel() const { return m_decoder.wheel(); }
    [[nodiscard]] size_t dropped() const { return m_bytes.dropped(); }

private:
    void handle_irq();

    lib::RingBuffer<uint8_t, kQueueSize> m_bytes;
    MousePacketDecoder m_decoder;
};

}  // namespace valk::drivers::ps2
