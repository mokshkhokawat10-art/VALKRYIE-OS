#include "kmain.hpp"

#include "arch/x86/cpu.hpp"
#include "arch/x86/cpuid.hpp"
#include "core/log.hpp"
#include "core/panic.hpp"
#include "drivers/qemu_debug_exit.hpp"
#include "memory/address.hpp"

namespace valk::core {

// Whether the CPU supports x86_64 long mode. Recorded only: the 32-bit kernel
// runs either way (ARCHITECTURE.md §3). External linkage so the boot tests can
// read it through GDB as well as in the serial log.
constinit bool cpu_long_mode = false;

}  // namespace valk::core

namespace {
constexpr uint32_t kMultiboot2BootMagic = 0x36D76289;
}  // namespace

// Initialization order and its reasons: ARCHITECTURE.md §3.
extern "C" void kmain(uint32_t magic, uint32_t boot_info_phys) {
    using namespace valk;

    if (log::init()) {
        log::write("serial: COM1 ready (16550, 115200 8N1)\n");
    }

    log::write("boot: Multiboot2 magic ");
    log::write_hex(magic, 8);
    if (magic != kMultiboot2BootMagic) {
        log::write(" is wrong, expected ");
        log::write_hex(kMultiboot2BootMagic, 8);
        log::write("\n");
        core::panic("wrong Multiboot2 magic");
    }
    // Parsed in ROADMAP 2.3.
    const mm::PhysAddr boot_info{boot_info_phys};
    log::write(" ok, boot info at ");
    log::write_hex(boot_info.value(), 8);
    log::write("\n");

    core::cpu_long_mode = arch::cpu_has_long_mode();
    log::write(core::cpu_long_mode ? "cpu: long mode present\n" : "cpu: long mode absent\n");

    log::write("kmain: initialization complete\n");
    log::flush();
    drivers::qemu_debug_exit(drivers::DebugExitCode::kSuccess);
    arch::halt_forever();
}
