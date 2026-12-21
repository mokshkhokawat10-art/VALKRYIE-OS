#pragma once

// A driver for QEMU's "edu" educational PCI device (ROADMAP 10.7, ARCHITECTURE.md
// §7), vendor 0x1234, device 0x11E8 (`-device edu`). It exists to exercise the
// driver framework end to end on hardware that answers: a memory BAR through
// an MMIO window, an interrupt (MSI, else shared INTx), bus-master DMA from a
// framework DMA buffer, attach at boot, a self-test in start() once interrupts
// are on, and detach.
//
// The device (QEMU docs/specs/edu.rst): BAR0, 1 MiB of registers;
//   0x00 identification 0xRRrr00ED   0x04 liveness: reads the inverse of the last write
//   0x08 factorial: write n, read n!  0x20 status: bit 0 computing, bit 7 interrupt when done
//   0x24 interrupt status (RO)        0x60 raise (ORs into it)   0x64 acknowledge (clears)
//   0x80 DMA source  0x88 destination  0x90 count  0x98 command: bit 0 run,
//        bit 1 direction (1: device to RAM), bit 2 interrupt when done
// Its DMA buffer is device address 0x40000, 4 KiB; it reaches RAM below 256 MiB.

#include <stdint.h>

#include "drivers/driver.hpp"

namespace valk::drivers::edu {

inline constexpr uint16_t kVendor = 0x1234;
inline constexpr uint16_t kDevice = 0x11E8;

// The driver instance, for the device manager's table.
[[nodiscard]] Driver& driver();

}  // namespace valk::drivers::edu
