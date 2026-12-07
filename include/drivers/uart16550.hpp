#pragma once

// 16550-compatible UART, the PC's serial ports (ARCHITECTURE.md §7). Polled
// output only: no interrupts, so it works before the IDT exists. Failures are
// returned, never logged: the driver sits below the log that uses it.

#include <stdint.h>

namespace valk::drivers {

inline constexpr uint16_t kCom1Port = 0x3F8;

class Uart16550 {
public:
    // Port base of the UART's eight registers. Touches no hardware.
    explicit constexpr Uart16550(uint16_t base) : m_base(base) {}

    // Sets 115200 baud, 8 data bits, no parity, 1 stop bit, FIFOs on and UART
    // interrupts off. Then sends one byte through the chip's loopback mode and
    // reads it back. False if it does not come back: no working UART at this
    // port. The other functions assume init() returned true.
    [[nodiscard]] bool init();

    // Waits until the transmitter can take a byte, then hands it over. False if
    // the transmitter never became ready.
    [[nodiscard]] bool write_byte(uint8_t byte);

    // Waits until every byte handed over has left the chip. False if it never did.
    [[nodiscard]] bool flush();

    [[nodiscard]] constexpr uint16_t base() const { return m_base; }

private:
    [[nodiscard]] bool wait_for_line_status(uint8_t mask) const;

    uint16_t m_base;
};

}  // namespace valk::drivers
