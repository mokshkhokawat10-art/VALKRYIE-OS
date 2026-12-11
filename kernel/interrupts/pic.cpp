#include "pic.hpp"

#include <stdint.h>

#include "arch/x86/io.hpp"
#include "core/assert.hpp"

namespace valk::pic {

namespace {

// Initialization command words (Intel 8259A data sheet). ICW1 goes to the
// command port and starts the sequence; ICW2-ICW4 follow on the data port.
constexpr uint8_t kIcw1Init = 0x10;
constexpr uint8_t kIcw1NeedsIcw4 = 0x01;  // the other bits 0: edge-triggered, cascade mode
constexpr uint8_t kIcw3MasterSlaveInputs = 1u << kCascadeIrq;  // which inputs have a slave
constexpr uint8_t kIcw3SlaveIdentity = kCascadeIrq;            // the master input it drives
constexpr uint8_t kIcw4Mode8086 = 0x01;  // the other bits 0: EOI by command, not buffered

// Operation command words, to the command port.
constexpr uint8_t kOcw2SpecificEoi = 0x60;  // | the input: clear its in-service bit
constexpr uint8_t kOcw3ReadIsr = 0x0B;      // the next read gives the in-service register

constexpr uint16_t kAllMasked = 0xFFFF;

// Bit n set: IRQ n masked (bit 2 unused, master_imr() derives the cascade).
// init() programs the chips to match.
constinit uint16_t line_mask = kAllMasked;

void write_masks() {
    arch::outb(kMasterDataPort, master_imr(line_mask));
    arch::outb(kSlaveDataPort, slave_imr(line_mask));
}

// One initialization word, then time for an old chip to take it.
void write_init_word(uint16_t port, uint8_t value) {
    arch::outb(port, value);
    arch::io_wait();
}

[[nodiscard]] uint8_t read_in_service(uint16_t command_port) {
    arch::outb(command_port, kOcw3ReadIsr);
    return arch::inb(command_port);
}

void send_specific_eoi(uint16_t command_port, uint8_t input) {
    arch::outb(command_port, static_cast<uint8_t>(kOcw2SpecificEoi | input));
}

void check_line(uint8_t irq) {
    VALK_ASSERT(irq < intr::kIrqCount && irq != kCascadeIrq, "pic: not an IRQ line");
}

[[nodiscard]] constexpr uint16_t line_bit(uint8_t irq) {
    return static_cast<uint16_t>(1u << irq);
}

}  // namespace

void init() {
    write_init_word(kMasterCommandPort, kIcw1Init | kIcw1NeedsIcw4);
    write_init_word(kSlaveCommandPort, kIcw1Init | kIcw1NeedsIcw4);
    write_init_word(kMasterDataPort, kMasterVectorBase);  // ICW2
    write_init_word(kSlaveDataPort, kSlaveVectorBase);
    write_init_word(kMasterDataPort, kIcw3MasterSlaveInputs);  // ICW3
    write_init_word(kSlaveDataPort, kIcw3SlaveIdentity);
    write_init_word(kMasterDataPort, kIcw4Mode8086);  // ICW4
    write_init_word(kSlaveDataPort, kIcw4Mode8086);

    // ICW1 cleared both IMRs, so every line has been open since; with
    // interrupts off nothing was delivered. Close them all.
    line_mask = kAllMasked;
    write_masks();
}

void mask(uint8_t irq) {
    check_line(irq);
    line_mask = static_cast<uint16_t>(line_mask | line_bit(irq));
    write_masks();
}

void unmask(uint8_t irq) {
    check_line(irq);
    line_mask = static_cast<uint16_t>(line_mask & ~line_bit(irq));
    write_masks();
}

bool is_spurious(uint8_t irq) {
    constexpr uint8_t kInputBit = 1u << (kMasterSpuriousIrq % kLinesPerChip);
    if (irq == kMasterSpuriousIrq) {
        return (read_in_service(kMasterCommandPort) & kInputBit) == 0;
    }
    if (irq == kSlaveSpuriousIrq) {
        return (read_in_service(kSlaveCommandPort) & kInputBit) == 0;
    }
    return false;
}

void end_of_interrupt(uint8_t irq) {
    check_line(irq);
    if (irq >= kLinesPerChip) {
        send_specific_eoi(kSlaveCommandPort, static_cast<uint8_t>(irq - kLinesPerChip));
        send_specific_eoi(kMasterCommandPort, kCascadeIrq);
    } else {
        send_specific_eoi(kMasterCommandPort, irq);
    }
}

void end_of_spurious_interrupt(uint8_t irq) {
    if (irq == kSlaveSpuriousIrq) {
        send_specific_eoi(kMasterCommandPort, kCascadeIrq);
    }
}

}  // namespace valk::pic
