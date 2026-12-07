#include "drivers/uart16550.hpp"

#include "arch/x86/io.hpp"

namespace valk::drivers {

namespace {

// Register offsets from the port base. While LCR.DLAB is set, offsets 0 and 1
// reach the baud-rate divisor instead of the data and interrupt-enable registers.
constexpr uint16_t kData = 0;             // write: THR, read: RBR
constexpr uint16_t kInterruptEnable = 1;  // IER
constexpr uint16_t kDivisorLow = 0;       // DLL (DLAB = 1)
constexpr uint16_t kDivisorHigh = 1;      // DLM (DLAB = 1)
constexpr uint16_t kFifoControl = 2;      // FCR (write only)
constexpr uint16_t kLineControl = 3;      // LCR
constexpr uint16_t kModemControl = 4;     // MCR
constexpr uint16_t kLineStatus = 5;       // LSR

constexpr uint8_t kLcrDlab = 0x80;
constexpr uint8_t kLcr8N1 = 0x03;           // 8 data bits, no parity, 1 stop bit; DLAB = 0
constexpr uint8_t kFcrEnableAndClear = 0xC7;  // FIFOs on, both cleared, 14-byte threshold
constexpr uint8_t kMcrLoopback = 0x1E;      // RTS, OUT1, OUT2, loopback
constexpr uint8_t kMcrNormal = 0x0F;        // DTR, RTS, OUT1, OUT2
constexpr uint8_t kLsrDataReady = 0x01;     // DR: a received byte is waiting
constexpr uint8_t kLsrThrEmpty = 0x20;      // THRE: the transmitter takes a byte
constexpr uint8_t kLsrTxEmpty = 0x40;       // TEMT: everything has been sent

constexpr uint16_t kDivisor115200 = 1;  // 1.8432 MHz / (16 * divisor) = 115200 baud
constexpr uint8_t kLoopbackTestByte = 0xAE;

// Line-status reads before a wait gives up. One byte at 115200 baud takes
// about 87 µs, far fewer reads than this, so only a dead or missing UART
// reaches the limit: it bounds the wait instead of hanging the kernel.
constexpr uint32_t kMaxStatusPolls = 1'000'000;

void write_register(uint16_t base, uint16_t offset, uint8_t value) {
    arch::outb(static_cast<uint16_t>(base + offset), value);
}

uint8_t read_register(uint16_t base, uint16_t offset) {
    return arch::inb(static_cast<uint16_t>(base + offset));
}

}  // namespace

bool Uart16550::init() {
    write_register(m_base, kInterruptEnable, 0x00);
    write_register(m_base, kLineControl, kLcrDlab);
    write_register(m_base, kDivisorLow, static_cast<uint8_t>(kDivisor115200 & 0xFF));
    write_register(m_base, kDivisorHigh, static_cast<uint8_t>(kDivisor115200 >> 8));
    write_register(m_base, kLineControl, kLcr8N1);
    write_register(m_base, kFifoControl, kFcrEnableAndClear);

    // In loopback mode the chip feeds its output back to its input, and nothing
    // reaches the line. A port with no UART reads 0xFF, which fails the check.
    // On failure the chip, if any, is left in loopback mode, so nothing reaches
    // the line either.
    write_register(m_base, kModemControl, kMcrLoopback);
    write_register(m_base, kData, kLoopbackTestByte);
    if (!wait_for_line_status(kLsrDataReady) ||
        read_register(m_base, kData) != kLoopbackTestByte) {
        return false;
    }
    write_register(m_base, kModemControl, kMcrNormal);
    return true;
}

bool Uart16550::write_byte(uint8_t byte) {
    if (!wait_for_line_status(kLsrThrEmpty)) {
        return false;
    }
    write_register(m_base, kData, byte);
    return true;
}

bool Uart16550::flush() {
    return wait_for_line_status(kLsrTxEmpty);
}

bool Uart16550::wait_for_line_status(uint8_t mask) const {
    for (uint32_t poll = 0; poll < kMaxStatusPolls; ++poll) {
        if ((read_register(m_base, kLineStatus) & mask) == mask) {
            return true;
        }
    }
    return false;
}

}  // namespace valk::drivers
