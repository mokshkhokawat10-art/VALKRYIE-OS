#include "drivers/power.hpp"

#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "arch/x86/descriptors.hpp"
#include "arch/x86/io.hpp"

namespace valk::drivers::power {

namespace {

constexpr uint16_t kControllerStatusPort = 0x64;
constexpr uint16_t kControllerCommandPort = 0x64;
constexpr uint8_t kStatusInputFull = 1u << 1;  // the controller has not taken the last byte
constexpr uint8_t kCommandPulseReset = 0xFE;

constexpr uint32_t kControllerWaitLimit = 100'000;
constexpr uint32_t kSettleDelay = 10'000;  // io_wait() calls, about 10 ms

struct PowerOffPort {
    uint16_t m_port;
    uint16_t m_value;  // SLP_EN with the S5 sleep type of that machine
};

constexpr PowerOffPort kPowerOffPorts[] = {
    {0x604, 0x2000},   // QEMU (i440FX PIIX4 and Q35 ICH9 PM1a control)
    {0xB004, 0x2000},  // Bochs, QEMU before 2.0
    {0x4004, 0x3400},  // VirtualBox
};

void settle() {
    for (uint32_t i = 0; i < kSettleDelay; ++i) {
        arch::io_wait();
    }
}

}  // namespace

void reset_via_keyboard_controller() {
    for (uint32_t i = 0; i < kControllerWaitLimit; ++i) {
        if ((arch::inb(kControllerStatusPort) & kStatusInputFull) == 0) {
            break;
        }
    }
    arch::outb(kControllerCommandPort, kCommandPulseReset);
    settle();
}

void reset_via_triple_fault() {
    arch::disable_interrupts();
    // A zero-limit IDT has no gates: the breakpoint cannot be delivered, nor
    // the #GP that follows, nor the #DF; the third fault resets the CPU.
    const arch::DescriptorTablePointer empty{0, 0};
    arch::load_idt(empty);
    asm volatile("int3" : : : "memory");
    arch::halt_forever();
}

void power_off_emulator() {
    for (const PowerOffPort& target : kPowerOffPorts) {
        arch::outw(target.m_port, target.m_value);
        settle();
    }
}

}  // namespace valk::drivers::power
