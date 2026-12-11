#include "kmain.hpp"

#include "arch/x86/cpu.hpp"
#include "arch/x86/cpuid.hpp"
#include "boot/boot_info.hpp"
#include "boot/multiboot2.hpp"
#include "console/console.hpp"
#include "console/vga_screen.hpp"
#include "core/assert.hpp"
#include "core/gdt.hpp"
#include "core/log.hpp"
#include "core/log_sinks.hpp"
#include "core/panic.hpp"
#include "drivers/qemu_debug_exit.hpp"
#include "drivers/vga_text.hpp"
#include "interrupts/idt.hpp"
#include "interrupts/irq.hpp"
#include "interrupts/vectors.hpp"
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

constexpr StringView kSerialReady = "serial: COM1 ready (16550, 115200 8N1)";
constexpr StringView kSerialMissing = "serial: no UART at COM1, logging to VGA only";

// The kernel console on the VGA text screen, and the boot log's sinks: COM1 and
// that console (ARCHITECTURE.md §7).
constinit valk::console::VgaScreen vga_screen;
constinit valk::console::Console kernel_console;
constinit valk::log::SerialSink serial_sink{valk::drivers::kCom1Port};
constinit valk::log::ConsoleSink console_sink{kernel_console};

// kmain registers fewer sinks than log::kMaxSinks, so a full registry is a bug.
void attach_sink(valk::log::Sink& sink) {
    const bool attached = valk::log::add_sink(sink);
    VALK_ASSERT(attached, "log: no free sink slot");
}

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

// Writes `text` in `fg` on black on the console, then returns to light grey.
// Line ends are always written in light grey: when a '\n' scrolls the screen,
// the new row takes the current colours, and the cells of the screen should not
// depend on whether it scrolled.
void write_colored(valk::console::Color fg, StringView text) {
    using valk::console::Color;
    kernel_console.set_color(fg, Color::kBlack);
    valk::log::write(text);
    kernel_console.set_color(Color::kLightGray, Color::kBlack);
}

// The banner on every log output. The colours apply on the console only.
void print_banner() {
    using valk::console::Color;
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
    //    serial show the same lines. Without a UART the sink is not registered.
    const bool serial_ok = serial_sink.init();
    if (serial_ok) {
        attach_sink(serial_sink);
    }

    // 2. The Multiboot2 magic, before the display is touched. A wrong magic
    //    stops the kernel here, with the same serial log as before VGA existed.
    if (magic != boot::mb2::kBootloaderMagic) {
        if (serial_ok) {
            log::info(kSerialReady);
        }
        log::info("boot: Multiboot2 magic 0x%08X is wrong, expected 0x%08X", magic,
                  boot::mb2::kBootloaderMagic);
        core::panic("wrong Multiboot2 magic");
    }

    // 2b. The boot information, parsed before the console: its framebuffer tag
    //     will choose the console's screen (ROADMAP 3.4). A malformed structure
    //     stops the kernel here, like a wrong magic, with the reason on serial.
    const mm::PhysAddr boot_info{boot_info_phys};
    if (const boot::ParseStatus status = boot::init(boot_info); status != boot::ParseStatus::kOk) {
        if (serial_ok) {
            log::info(kSerialReady);
        }
        log::error("boot: Multiboot2 boot information at 0x%08X: %s", boot_info.value(),
                   boot::status_name(status));
        core::panic("bad Multiboot2 boot information");
    }

    // 3. The console on the VGA text display. Core maps the buffer; the driver
    //    gets it mapped (ARCHITECTURE.md §7).
    mm::VirtAddr vga_buffer;
    if (!mm::phys_to_virt(drivers::vga::kTextBufferPhys, sizeof(drivers::vga::TextBuffer),
                          vga_buffer)) {
        core::panic("VGA text buffer is not mapped");
    }
    vga_screen.init(*vga_buffer.as_ptr<volatile drivers::vga::TextBuffer>());
    kernel_console.attach(vga_screen);
    attach_sink(console_sink);

    // 4. The banner and the boot log, on serial and VGA.
    print_banner();
    log::info("%s", serial_ok ? kSerialReady : kSerialMissing);
    log::info("vga: %ux%u text, buffer at phys 0x%08X, virt 0x%08X", drivers::vga::kColumns,
              drivers::vga::kRows, drivers::vga::kTextBufferPhys.value(), vga_buffer.value());

    log::info("boot: Multiboot2 magic 0x%08X ok, boot info at 0x%08X", magic, boot_info.value());
    boot::log_summary();

    core::cpu_long_mode = arch::cpu_has_long_mode();
    log::info("cpu: long mode %s", core::cpu_long_mode ? "present" : "absent");

    // 5. The kernel GDT and TSS replace the boot GDT (ARCHITECTURE.md §5).
    gdt::init();
    log::info("gdt: kernel GDT and TSS loaded, code 0x%02X, data 0x%02X, TSS 0x%02X",
              gdt::kKernelCodeSelector, gdt::kKernelDataSelector, gdt::kTssSelector);

    // 6. The IDT, after the GDT: from here on a CPU exception is reported and
    //    halts the kernel instead of resetting the machine (ARCHITECTURE.md §5).
    idt::init();
    log::info("idt: %u interrupt gates loaded, exceptions 0-%u report and halt, #DF on IST%u",
              intr::kVectorCount, intr::kExceptionCount - 1, gdt::kDoubleFaultIst);

    // 7. The PICs, remapped past the exceptions with every line masked. Drivers
    //    register a handler and unmask their line; interrupts stay off until
    //    kmain's sti (ARCHITECTURE.md §3, §5).
    irq::init();
    log::info("irq: 8259 PICs remapped to vectors %u-%u, all lines masked", intr::kIrqVectorBase,
              intr::kIrqVectorBase + intr::kIrqCount - 1);

    log::info("kmain: initialization complete");
    log::flush();
    drivers::qemu_debug_exit(drivers::DebugExitCode::kSuccess);
    arch::halt_forever();
}
