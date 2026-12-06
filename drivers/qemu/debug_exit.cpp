#include "drivers/qemu_debug_exit.hpp"

#include "arch/x86/io.hpp"

namespace valk::drivers {

namespace {
constexpr uint16_t kDebugExitPort = 0xF4;  // iobase in the tests' -device option
}  // namespace

void qemu_debug_exit(DebugExitCode code) {
    arch::outb(kDebugExitPort, static_cast<uint8_t>(code));
}

}  // namespace valk::drivers
