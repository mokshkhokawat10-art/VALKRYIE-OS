#include "core/panic.hpp"

#include "arch/x86/cpu.hpp"
#include "core/log.hpp"
#include "drivers/qemu_debug_exit.hpp"

namespace valk::core {

void panic(lib::StringView message) {
    // Interrupts off first, so nothing runs between the broken invariant and
    // the halt.
    arch::disable_interrupts();
    log::ensure_line_start();
    log::write("PANIC: ");
    log::write(message);
    log::write("\n");
    log::flush();
    drivers::qemu_debug_exit(drivers::DebugExitCode::kFailure);
    arch::halt_forever();
}

}  // namespace valk::core
