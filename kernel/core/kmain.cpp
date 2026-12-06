#include "kmain.hpp"

#include "arch/x86/cpu.hpp"
#include "arch/x86/cpuid.hpp"
#include "drivers/qemu_debug_exit.hpp"

namespace valk::core {

// Whether the CPU supports x86_64 long mode. Recorded only: the 32-bit kernel
// runs either way (ARCHITECTURE.md §3). Serial logging arrives in ROADMAP 1.5;
// until then the boot tests read this variable through GDB, which is why it has
// external linkage.
constinit bool cpu_long_mode = false;

}  // namespace valk::core

namespace {
constexpr uint32_t kMultiboot2BootMagic = 0x36D76289;
}  // namespace

extern "C" void kmain(uint32_t magic, [[maybe_unused]] uint32_t boot_info_phys) {
    // boot_info_phys is parsed in ROADMAP 2.3.
    valk::core::cpu_long_mode = valk::arch::cpu_has_long_mode();

    using valk::drivers::DebugExitCode;
    const DebugExitCode result =
        magic == kMultiboot2BootMagic ? DebugExitCode::kSuccess : DebugExitCode::kFailure;
    valk::drivers::qemu_debug_exit(result);
    valk::arch::halt_forever();
}
