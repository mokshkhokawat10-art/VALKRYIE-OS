#include "kmain.hpp"

#include "arch/x86/cpu.hpp"
#include "arch/x86/cpuid.hpp"
#include "core/log.hpp"
#include "core/panic.hpp"
#include "drivers/qemu_debug_exit.hpp"
#include "drivers/vga_text.hpp"
#include "memory/address.hpp"
#include "memory/phys_map.hpp"

namespace valk::core {

// Whether the CPU supports x86_64 long mode. Since the x86_64 migration kmain
// runs only on a CPU that has it (boot/entry32.asm stops otherwise); the value
// is the record the boot log prints (ARCHITECTURE.md §3). External linkage so
// the boot tests can read it through GDB as well as in the serial log.
constinit bool cpu_long_mode = false;

}  // namespace valk::core

namespace {

using valk::lib::StringView;

constexpr uint32_t kMultiboot2BootMagic = 0x36D76289;

constexpr StringView kSerialReady = "serial: COM1 ready (16550, 115200 8N1)\n";
constexpr StringView kSerialMissing = "serial: no UART at COM1, logging to VGA only\n";

// Banner lines are at most 78 characters, narrower than the screen: a full
// 80-column row wraps before its '\n' and would leave an empty row.
constexpr size_t kBannerWidth = 78;
constexpr StringView kBannerRule =
    "==============================================================================";
constexpr StringView kBannerIndent = "  ";
constexpr StringView kBannerName = "VALKRYIE OS";
constexpr StringView kBannerVersion = " 0.1.0";
// Chosen by pointer width, so the label stays right after the x86_64 migration
// (ARCHITECTURE.md §12) without an edit.
constexpr StringView kBannerMode =
    sizeof(void*) == 4 ? "x86, 32-bit protected mode" : "x86_64, 64-bit long mode";
constexpr StringView kBannerTagline =
    "  Experimental hobby operating system. Freestanding C++20, booted by GRUB 2.";
constexpr StringView kBannerSpaces =
    "                                                                              ";

constexpr size_t kBannerTitleWidth =
    kBannerIndent.size() + kBannerName.size() + kBannerVersion.size() + kBannerMode.size();
static_assert(kBannerRule.size() == kBannerWidth && kBannerSpaces.size() == kBannerWidth);
static_assert(kBannerTitleWidth < kBannerWidth && kBannerTagline.size() <= kBannerWidth);

// Writes `text` in `fg` on black on VGA, then returns to light grey. Line ends
// are always written in light grey: when a '\n' scrolls the screen, the new row
// takes the current colours, and the cells of the screen should not depend on
// whether it scrolled.
void write_colored(valk::drivers::vga::Color fg, StringView text) {
    using valk::drivers::vga::Color;
    valk::log::set_vga_color(fg, Color::kBlack);
    valk::log::write(text);
    valk::log::set_vga_color(Color::kLightGray, Color::kBlack);
}

// The banner on every log output. The colours apply on VGA only.
void print_banner() {
    using valk::drivers::vga::Color;
    namespace log = valk::log;

    write_colored(Color::kLightCyan, kBannerRule);
    log::write("\n");

    // Name and version on the left, the CPU mode right-aligned to kBannerWidth.
    log::write(kBannerIndent);
    write_colored(Color::kWhite, kBannerName);
    log::write(kBannerVersion);
    log::write(StringView{kBannerSpaces.data(), kBannerWidth - kBannerTitleWidth});
    log::write(kBannerMode);
    log::write("\n");
    log::write(kBannerTagline);
    log::write("\n");

    write_colored(Color::kLightCyan, kBannerRule);
    log::write("\n\n");
}

}  // namespace

// Initialization order and its reasons: ARCHITECTURE.md §3.
extern "C" void kmain(uint32_t magic, uint32_t boot_info_phys) {
    using namespace valk;

    // 1. Serial, silently: its status line follows the banner, so that VGA and
    //    serial show the same lines.
    const bool serial_ok = log::init();

    // 2. The Multiboot2 magic, before the display is touched. A wrong magic
    //    stops the kernel here, with the same serial log as before VGA existed.
    if (magic != kMultiboot2BootMagic) {
        if (serial_ok) {
            log::write(kSerialReady);
        }
        log::write("boot: Multiboot2 magic ");
        log::write_hex(magic, 8);
        log::write(" is wrong, expected ");
        log::write_hex(kMultiboot2BootMagic, 8);
        log::write("\n");
        core::panic("wrong Multiboot2 magic");
    }

    // 3. VGA text display. Core maps the buffer; the driver gets it mapped
    //    (ARCHITECTURE.md §7).
    mm::VirtAddr vga_buffer;
    if (!mm::phys_to_virt(drivers::vga::kTextBufferPhys, sizeof(drivers::vga::TextBuffer),
                          vga_buffer)) {
        core::panic("VGA text buffer is not mapped");
    }
    log::attach_vga(*vga_buffer.as_ptr<volatile drivers::vga::TextBuffer>());

    // 4. The banner and the boot log, on serial and VGA.
    print_banner();
    log::write(serial_ok ? kSerialReady : kSerialMissing);
    log::write("vga: 80x25 text, buffer at phys ");
    log::write_hex(drivers::vga::kTextBufferPhys.value(), 8);
    log::write(", virt ");
    log::write_hex(vga_buffer.value(), 8);
    log::write("\n");

    // Parsed in ROADMAP 2.3.
    const mm::PhysAddr boot_info{boot_info_phys};
    log::write("boot: Multiboot2 magic ");
    log::write_hex(magic, 8);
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
