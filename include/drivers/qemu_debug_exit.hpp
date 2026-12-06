#pragma once

// QEMU's isa-debug-exit device: lets the kernel end a test run with a status.
// The boot tests attach it with `-device isa-debug-exit,iobase=0xf4,iosize=0x04`
// (tests/boot/boot_test.sh). Writing `code` makes QEMU exit with status
// (code << 1) | 1. Without the device (e.g. `make run`) the write is ignored and
// qemu_debug_exit() returns.

#include <stdint.h>

namespace valk::drivers {

enum class DebugExitCode : uint8_t {
    kSuccess = 0x10,  // QEMU exit status 33
    kFailure = 0x11,  // QEMU exit status 35
};

void qemu_debug_exit(DebugExitCode code);

}  // namespace valk::drivers
