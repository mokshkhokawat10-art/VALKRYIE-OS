#include "kmain.hpp"

#include "arch/x86/cpu.hpp"
#include "drivers/qemu_debug_exit.hpp"

namespace {
constexpr uint32_t kMultiboot2BootMagic = 0x36D76289;
}  // namespace

extern "C" void kmain(uint32_t magic, [[maybe_unused]] uint32_t boot_info_phys) {
    // boot_info_phys is parsed in ROADMAP 2.3.
    using valk::drivers::DebugExitCode;
    const DebugExitCode result =
        magic == kMultiboot2BootMagic ? DebugExitCode::kSuccess : DebugExitCode::kFailure;
    valk::drivers::qemu_debug_exit(result);
    valk::arch::halt_forever();
}
