#include "kmain.hpp"

#include "about/about.hpp"
#include "acpi/acpi.hpp"
#include "acpi/power.hpp"
#include "applications/applications.hpp"
#include "arch/x86/cpu.hpp"
#include "arch/x86/cpuid.hpp"
#include "boot/boot_info.hpp"
#include "boot/multiboot2.hpp"
#include "console/console.hpp"
#include "console/framebuffer_screen.hpp"
#include "console/vga_screen.hpp"
#include "core/assert.hpp"
#include "core/gdt.hpp"
#include "core/log.hpp"
#include "core/log_sinks.hpp"
#include "core/panic.hpp"
#include "core/version.hpp"
#include "devices/manager.hpp"
#include "drivers/driver.hpp"
#include "drivers/framebuffer.hpp"
#include "drivers/keyboard.hpp"
#include "drivers/ps2_keyboard.hpp"
#include "drivers/ps2_mouse.hpp"
#include "drivers/qemu_debug_exit.hpp"
#include "drivers/rtc.hpp"
#include "drivers/vga_text.hpp"
#include "exec/demos.hpp"
#include "filemanager/filemanager.hpp"
#include "fs/initrd.hpp"
#include "fs/mounts.hpp"
#include "fs/node.hpp"
#include "fs/ramfs.hpp"
#include "fs/ustar.hpp"
#include "fs/vfs.hpp"
#include "gui/desktop.hpp"
#include "hardware/hardware.hpp"
#include "interrupts/apic.hpp"
#include "interrupts/idt.hpp"
#include "interrupts/irq.hpp"
#include "interrupts/msi.hpp"
#include "interrupts/syscall_entry.hpp"
#include "interrupts/vectors.hpp"
#include "lib/fixed_string.hpp"
#include "lib/inet.hpp"
#include "lib/span.hpp"
#include "memory/address.hpp"
#include "memory/frame_bitmap.hpp"
#include "memory/heap.hpp"
#include "memory/kernel_image.hpp"
#include "memory/layout.hpp"
#include "memory/phys_map.hpp"
#include "memory/pmm.hpp"
#include "memory/vmm.hpp"
#include "monitor/monitor.hpp"
#include "net/net.hpp"
#include "netmgr/netmgr.hpp"
#include "pci/interrupts.hpp"
#include "pci/pci.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"
#include "process/user_mode.hpp"
#include "services/services.hpp"
#include "settings/settings.hpp"
#include "shell/shell.hpp"
#include "storage/ata_disks.hpp"
#include "storage/demos.hpp"
#include "storage/partitions.hpp"
#include "storage/registry.hpp"
#include "syscall/abi.hpp"
#include "syscall/app_demos.hpp"
#include "syscall/demos.hpp"
#include "syscall/file_demos.hpp"
#include "syscall/syscall.hpp"
#include "systeminfo/systeminfo.hpp"
#include "sys/system.hpp"
#include "terminal/terminal.hpp"
#include "time/timer.hpp"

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
constexpr StringView kSerialMissing = "serial: no UART at COM1, logging to the screen only";

// The kernel console, on the framebuffer or on the VGA text screen, and the
// boot log's sinks: COM1 and that console (ARCHITECTURE.md §7).
constinit valk::drivers::fb::Framebuffer framebuffer;
constinit valk::console::FramebufferScreen framebuffer_screen;
constinit valk::console::VgaScreen vga_screen;
constinit valk::console::Console kernel_console;
constinit valk::log::SerialSink serial_sink{valk::drivers::kCom1Port};
constinit valk::log::ConsoleSink console_sink{kernel_console};

// Input: the PS/2 keyboard and the terminal on the kernel console (ROADMAP 3.1, 3.5).
constinit valk::drivers::ps2::Keyboard keyboard;
constinit valk::terminal::Terminal terminal{kernel_console};

// The graphical desktop (ROADMAP Day 6): the PS/2 mouse, and the applications
// its start menu and icons launch, each as a kernel thread.
constinit valk::drivers::ps2::Mouse mouse;
// The names differ from the ring-3 programs in /bin (files, sysinfo, launcher).
constexpr valk::gfx::desktop::App kDesktopApps[] = {
    {"filemanager", "File Manager", "Files", valk::gfx::Icon::kFolder,
     &valk::filemanager::main},
    {"apps", "Applications", "Apps", valk::gfx::Icon::kApplications,
     &valk::applications::main},
    {"monitor", "System Monitor", "Monitor", valk::gfx::Icon::kMonitor, &valk::monitor::main},
    {"systeminfo", "System Information", "System", valk::gfx::Icon::kSystemInfo,
     &valk::systeminfo::main},
    // ROADMAP 10.10: devices, drivers, interrupts.
    {"devmgr", "Device Manager", "Devices", valk::gfx::Icon::kHardware, &valk::hardware::main},
    // ROADMAP 12.11: interfaces, DHCP, ping, DNS, diagnosis.
    {"netmgr", "Network Manager", "Network", valk::gfx::Icon::kNetwork, &valk::netmgr::main},
    {"settings", "Settings", "Settings", valk::gfx::Icon::kSettings, &valk::settings::main},
    {"about", "About VALKRYIE", "About", valk::gfx::Icon::kAbout, &valk::about::main},
};

// The same applications for the shell's `run` (ROADMAP 7.1).
constexpr valk::services::Program kPrograms[] = {
    {"filemanager", "File Manager: browse, create, rename, delete", &valk::filemanager::main,
     true},
    {"apps", "Applications: start programs from /bin", &valk::applications::main, true},
    {"monitor", "System Monitor: CPU load, memory, threads", &valk::monitor::main, true},
    {"systeminfo", "System Information: hardware, storage", &valk::systeminfo::main, true},
    {"devmgr", "Device Manager: devices, drivers, interrupts (ROADMAP 10.10)",
     &valk::hardware::main, true},
    {"netmgr", "Network Manager: addresses, ping, DNS", &valk::netmgr::main, true},
    {"settings", "Settings: wallpaper, display, power", &valk::settings::main, true},
    {"about", "About VALKRYIE OS: version and build", &valk::about::main, true},
};

// The input IRQ handlers: the driver's (through the services for the
// keyboard, which wake the input thread), then a wake-up of the desktop
// thread, which sleeps between frames when nothing happens (ROADMAP 7.2).
void on_keyboard_irq(void* keyboard_driver) {
    valk::services::keyboard_irq(keyboard_driver);
    valk::gfx::desktop::wake();
}

void on_mouse_irq(void* mouse_driver) {
    valk::drivers::ps2::Mouse::irq_handler(mouse_driver);
    valk::gfx::desktop::wake();
}

// The scheduler's exit hook once the desktop runs: an application that ends
// without closing its windows does not leave them behind (ROADMAP 7.2).
void close_windows_of(valk::sched::ThreadId thread) {
    static_cast<void>(valk::gfx::wm::destroy_windows_of(thread));
}

// kmain registers fewer sinks than log::kMaxSinks, so a full registry is a bug.
void attach_sink(valk::log::Sink& sink) {
    const bool attached = valk::log::add_sink(sink);
    VALK_ASSERT(attached, "log: no free sink slot");
}

// The framebuffer console, when GRUB set an RGB mode that the driver can draw
// in (ROADMAP 3.2-3.4). Returns why it cannot be used, or an empty view once
// the console is on it; `base` is then the framebuffer's virtual address.
// Core maps the framebuffer; the driver gets it mapped (ARCHITECTURE.md §7).
StringView attach_framebuffer_console(valk::mm::VirtAddr& base) {
    namespace boot = valk::boot;
    namespace fb = valk::drivers::fb;

    const boot::BootInfo& info = boot::info();
    if (!info.has_framebuffer()) {
        return "no framebuffer from the boot loader";
    }
    const boot::FramebufferInfo& mode = info.framebuffer();
    if (mode.m_type != boot::FramebufferType::kRgb) {
        return "not a direct-colour (RGB) framebuffer";
    }
    const fb::Format format{
        .m_width = mode.m_width,
        .m_height = mode.m_height,
        .m_pitch = mode.m_pitch,
        .m_bpp = mode.m_bpp,
        .m_red = {mode.m_red.m_position, mode.m_red.m_size},
        .m_green = {mode.m_green.m_position, mode.m_green.m_size},
        .m_blue = {mode.m_blue.m_position, mode.m_blue.m_size},
    };
    if (const fb::Status status = fb::check_format(format); status != fb::Status::kOk) {
        return fb::status_name(status);
    }
    const uint64_t size = uint64_t{mode.m_pitch} * mode.m_height;
    if (!valk::mm::phys_to_virt(mode.m_address, size, base)) {
        return "framebuffer outside the direct map";
    }
    if (const fb::Status status = framebuffer.init(base.as_ptr<volatile uint8_t>(), size, format);
        status != fb::Status::kOk) {
        return fb::status_name(status);
    }
    if (!framebuffer_screen.init(framebuffer)) {
        return "framebuffer smaller than one character";
    }
    kernel_console.attach(framebuffer_screen);
    return {};
}

// The console on the VGA text display: the fallback (ROADMAP 3.6). Returns the
// text buffer's virtual address.
valk::mm::VirtAddr attach_vga_console() {
    namespace vga = valk::drivers::vga;
    valk::mm::VirtAddr buffer;
    if (!valk::mm::phys_to_virt(vga::kTextBufferPhys, sizeof(vga::TextBuffer), buffer)) {
        valk::core::panic("VGA text buffer is not mapped");
    }
    vga_screen.init(*buffer.as_ptr<volatile vga::TextBuffer>());
    kernel_console.attach(vga_screen);
    return buffer;
}

// The PMM, the VMM and the heap, in that order: each is built on the one
// before. Without memory the kernel cannot go on, so a failure panics.
void start_memory() {
    using namespace valk;

    if (const pmm::InitStatus status = pmm::init(boot::info()); status != pmm::InitStatus::kOk) {
        log::error("pmm: %s", pmm::status_name(status));
        core::panic("no physical memory allocator");
    }
    const pmm::Stats frames = pmm::stats();
    log::info("pmm: %u MiB available, %u frames below 0x%X managed, %u free; bitmap %u KiB at "
              "0x%08X",
              frames.m_available_bytes >> 20, frames.m_frame_count,
              frames.m_frame_count << mm::kFrameShift, frames.m_free_frames,
              frames.m_bitmap_bytes >> 10, frames.m_bitmap.value());
    if (frames.m_ignored_bytes != 0) {
        log::warn("pmm: %u MiB above the 4 GiB direct map not managed",
                  frames.m_ignored_bytes >> 20);
    }

    vmm::init();
    log::info("vmm: kernel page tables at 0x%08X, NX %s; .text R-X, .rodata R--, .data/.bss "
              "RW-, identity map removed",
              vmm::kernel_root().value(),
              vmm::nx_enabled() ? StringView{"on"} : StringView{"unsupported"});
    log::info("vmm: kernel stack 0x%016X-0x%016X, guard page at 0x%016X unmapped",
              mm::kernel_stack().m_start.value(), mm::kernel_stack().m_end.value(),
              mm::kernel_stack_guard().m_start.value());

    heap::init();
    log::info("heap: at 0x%016X, %u KiB mapped, up to %u MiB", mm::kHeapBase,
              heap::stats().m_mapped_bytes >> 10, mm::kHeapMaxSize >> 20);
}

// ACPI, the local APIC, PCI and the ACPI fixed hardware (ROADMAP 10.1-10.6).
// Whatever is missing is logged and left out; the kernel runs as before
// without it: no MSI without the local APIC, mechanism #1 without a usable
// MCFG, the emulators' power-off ports without ACPI.
void start_hardware_discovery() {
    using namespace valk;

    static_cast<void>(acpi::init());

    const acpi::Madt* const madt = acpi::madt();
    const uint64_t madt_apic =
        madt == nullptr ? 0
        : madt->m_local_apic_override != 0 ? madt->m_local_apic_override
                                           : madt->m_local_apic_address;
    if (const apic::Status status = apic::init(madt_apic); status == apic::Status::kOk) {
        const apic::Info apic = apic::info();
        log::info("apic: local APIC %u at 0x%08X (%s), version 0x%02X, %u LVT entries; "
                  "virtual-wire mode: LINT0 ExtINT (the 8259s), LINT1 NMI",
                  apic.m_id, apic.m_base,
                  apic.m_x2apic ? StringView{"x2APIC, MSRs"} : StringView{"xAPIC, MMIO"},
                  apic.m_version, apic.m_lvt_entries);
        log::info("msi: vectors 0x%02X-0x%02X for MSI and MSI-X, to APIC %u", msi::kFirstVector,
                  msi::kLastVector, apic.m_id);
        if (madt_apic != 0 && madt_apic != apic.m_base) {
            log::warn("apic: the MADT says 0x%08X; the MSR's address is used", madt_apic);
        }
    } else {
        log::warn("apic: %s; no MSI: PCI functions use INTx", apic::status_name(status));
    }

    // ECAM where the MCFG describes segment 0, else mechanism #1.
    pci::EcamWindow window;
    const pci::EcamWindow* ecam = nullptr;
    if (const acpi::Mcfg* const mcfg = acpi::mcfg(); mcfg != nullptr) {
        for (uint8_t i = 0; i < mcfg->m_count; ++i) {
            const acpi::McfgEntry& entry = mcfg->m_entries[i];
            if (entry.m_segment == 0) {
                window = pci::EcamWindow{mm::PhysAddr{entry.m_base}, 0, entry.m_start_bus,
                                         entry.m_end_bus};
                ecam = &window;
                break;
            }
        }
    }
    const pci::Access access = pci::init_access(ecam);
    if (ecam != nullptr && access != pci::Access::kEcam) {
        log::warn("pci: the MCFG's ECAM window does not answer as the bus does; not used");
    }
    pci::enumerate();

    static_cast<void>(acpi::power::init());
}

// The legacy devices kmain set up itself, for the device registry (ROADMAP
// 10.8), with the outcome of their initialization. The mouse's record is
// updated when the desktop starts it (start_mouse()).
constinit valk::dev::DeviceId mouse_device = valk::dev::kNoDevice;

void register_platform_devices(bool serial_ok, bool keyboard_ok, bool on_framebuffer) {
    using namespace valk;
    using dev::InterruptMode;
    using dev::Resource;
    using dev::ResourceKind;
    using dev::State;
    using drivers::DeviceClass;

    constexpr Resource kPic[] = {{ResourceKind::kIoPorts, 0x20, 2},
                                 {ResourceKind::kIoPorts, 0xA0, 2}};
    constexpr Resource kPit[] = {{ResourceKind::kIoPorts, 0x40, 4}, {ResourceKind::kIrq, 0, 1}};
    constexpr Resource kRtc[] = {{ResourceKind::kIoPorts, 0x70, 2}};
    constexpr Resource kCom1[] = {{ResourceKind::kIoPorts, 0x3F8, 8}};
    constexpr Resource kKeyboard[] = {{ResourceKind::kIoPorts, 0x60, 1},
                                      {ResourceKind::kIoPorts, 0x64, 1},
                                      {ResourceKind::kIrq, 1, 1}};
    constexpr Resource kMouse[] = {{ResourceKind::kIrq, 12, 1}};
    constexpr Resource kVga[] = {{ResourceKind::kIoPorts, 0x3D4, 2},
                                 {ResourceKind::kMemory, 0xB8000, 4000}};

    const dev::PlatformDevice devices[] = {
        {"pic", "Two 8259A PICs, vectors 32-47", DeviceClass::kInterruptController, "pic",
         State::kBound, "every ISA and PCI line; the cascade on IRQ 2", InterruptMode::kNone,
         0xFF, lib::Span<const Resource>{kPic}},
        {"pit", "8254 programmable interval timer", DeviceClass::kTimer, "pit", State::kBound,
         "channel 0 at 99.998 Hz: the system tick", InterruptMode::kIrq, 0,
         lib::Span<const Resource>{kPit}},
        {"rtc", "CMOS real-time clock", DeviceClass::kTimer, "rtc", State::kBound,
         "the date and time, polled", InterruptMode::kNone, 0xFF, lib::Span<const Resource>{kRtc}},
        {"com1", "16550 UART (COM1)", DeviceClass::kSerial, serial_ok ? "uart16550" : "",
         serial_ok ? State::kBound : State::kAbsent,
         serial_ok ? "115200 8N1, polled; the log's first sink" : "no UART at port 0x3F8",
         InterruptMode::kNone, 0xFF, lib::Span<const Resource>{kCom1}},
        {"ps2kbd", "PS/2 keyboard (8042 port 1)", DeviceClass::kInput,
         keyboard_ok ? "ps2-keyboard" : "", keyboard_ok ? State::kBound : State::kAbsent,
         keyboard_ok ? "scancode set 1, US layout" : "the 8042 or the keyboard did not answer",
         keyboard_ok ? InterruptMode::kIrq : InterruptMode::kNone, 1,
         lib::Span<const Resource>{kKeyboard}},
        {"ps2mouse", "PS/2 mouse (8042 port 2)", DeviceClass::kInput, "", State::kUnused,
         "not started: only the desktop reads it", InterruptMode::kNone, 12,
         lib::Span<const Resource>{kMouse}},
    };
    for (const dev::PlatformDevice& device : devices) {
        dev::DeviceId id = dev::kNoDevice;
        if (dev::add_platform(device, id) != dev::Status::kOk) {
            log::warn("dev: registry full; %s not recorded", device.m_name);
            continue;
        }
        if (device.m_name == "ps2mouse") {
            mouse_device = id;
        }
    }

    // The display: the framebuffer, under the PCI function whose BAR holds it.
    dev::DeviceId id = dev::kNoDevice;
    if (on_framebuffer) {
        const boot::FramebufferInfo& mode = boot::info().framebuffer();
        const Resource memory[] = {{ResourceKind::kMemory, mode.m_address.value(),
                                    uint64_t{mode.m_pitch} * mode.m_height}};
        lib::FixedString<dev::kMaxDescription + 1> description;
        description.format("Linear framebuffer %ux%u, %u bpp", mode.m_width, mode.m_height,
                           mode.m_bpp);
        dev::PlatformDevice fb{"fb0", description.view(), DeviceClass::kDisplay, "framebuffer",
                               State::kBound, "the console and the desktop draw on it",
                               InterruptMode::kNone, 0xFF, lib::Span<const Resource>{memory},
                               dev::find_by_memory(mode.m_address.value())};
        static_cast<void>(dev::add_platform(fb, id));
    } else {
        const dev::PlatformDevice vga{"vga", "VGA text mode, 80x25", DeviceClass::kDisplay,
                                      "vga-text", State::kBound, "the console",
                                      InterruptMode::kNone, 0xFF,
                                      lib::Span<const Resource>{kVga}};
        static_cast<void>(dev::add_platform(vga, id));
    }
}

// The central device registry (ROADMAP 10.7, 10.8): the ACPI-described
// devices, the PCI functions and the legacy devices, then the driver table
// offered every PCI function. Interrupts are still off: a driver that needs them
// for its self-test does it in start(), later. The storage drivers (VirtIO
// block, AHCI: ROADMAP 11) register their disks while they attach, with polled
// I/O; their partitions are scanned and their FAT32 volumes mounted here, as the
// ATA disks' were before (ROADMAP 11.10), and then every block device gets its
// record, under its controller.
void start_device_registry(bool serial_ok, bool keyboard_ok, bool on_framebuffer) {
    using namespace valk;
    dev::init();
    dev::add_acpi_devices();
    dev::add_pci_functions();
    register_platform_devices(serial_ok, keyboard_ok, on_framebuffer);
    dev::bind_drivers();
    const size_t disks = storage::scan_all();
    if (disks != 0) {
        log::info("partitions: %u more disks scanned (PCI storage drivers)", disks);
        static_cast<void>(fs::mount_all());
    }
    dev::sync_storage_devices();
    const dev::Stats s = dev::stats();
    log::info("dev: %u devices: %u bound, %u without a driver, %u refused; %u drivers",
              s.m_devices, s.m_bound, s.m_no_driver, s.m_failed, s.m_drivers);
}

// A press of the power button (ROADMAP 10.6), in the "acpi" thread: what the
// shell's shutdown does, the disks synced first.
void on_power_button() {
    valk::log::info("acpi: shutting down at the power button's request");
    valk::sys::shutdown();
}

// The keyboard on IRQ1. False, with the reason logged, if there is none. The
// line's handler is the services' (ROADMAP 5.1): the driver's, then a wake-up
// of the thread that reads it.
bool start_keyboard() {
    namespace ps2 = valk::drivers::ps2;
    namespace irq = valk::irq;
    namespace log = valk::log;

    if (const ps2::Status status = keyboard.init(); status != ps2::Status::kOk) {
        log::warn("kbd: %s, no keyboard input", ps2::status_name(status));
        return false;
    }
    const irq::Status registered =
        irq::register_handler(irq::kKeyboard, &on_keyboard_irq, &keyboard);
    VALK_ASSERT(registered == irq::Status::kOk, "irq: the keyboard line is taken");
    const irq::Status unmasked = irq::unmask(irq::kKeyboard);
    VALK_ASSERT(unmasked == irq::Status::kOk, "irq: cannot unmask the keyboard line");
    log::info("kbd: PS/2 keyboard on IRQ%u, scancode set 1, US layout", irq::kKeyboard);
    return true;
}

// The initrd: the module GRUB loaded with the command line "initrd", or else
// the first module. Empty if there is none or it is outside the direct map.
[[nodiscard]] valk::lib::Span<const char> find_initrd(StringView& name) {
    using namespace valk;
    const lib::Span<const boot::Module> modules = boot::info().modules();
    if (modules.empty()) {
        return {};
    }
    const boot::Module* chosen = &modules[0];
    for (const boot::Module& module : modules) {
        if (module.m_command_line == "initrd") {
            chosen = &module;
            break;
        }
    }
    name = chosen->m_command_line;
    const uint64_t size = chosen->m_end.value() - chosen->m_start.value();
    mm::VirtAddr base;
    if (size == 0 || !mm::phys_to_virt(chosen->m_start, size, base)) {
        return {};
    }
    return {base.as_ptr<const char>(), static_cast<size_t>(size)};
}

// The root file system (ROADMAP 5.5): an empty ramfs, filled from the initrd
// if GRUB loaded one. Without it the shell still has an empty, writable root.
void start_filesystem() {
    using namespace valk;
    fs::Node* const root = fs::ramfs::create_root();
    if (root == nullptr) {
        core::panic("no memory for the root file system");
    }
    fs::mount_root(*root);

    StringView name;
    const lib::Span<const char> archive = find_initrd(name);
    if (archive.empty()) {
        log::warn("vfs: ramfs mounted on /, no initrd module: the root is empty");
        return;
    }
    fs::initrd::Result result;  // about 300 bytes, within the stack-object limit
    const bool unpacked = fs::initrd::unpack(archive, result);
    if (!unpacked) {
        log::warn("initrd: unpacking stopped at \"%s\": %s%s", StringView{result.m_failed_path},
                  result.m_archive_status != fs::ustar::Status::kEnd
                      ? fs::ustar::status_name(result.m_archive_status)
                      : StringView{},
                  result.m_fs_status != fs::Status::kOk ? fs::status_name(result.m_fs_status)
                                                        : StringView{});
    }
    log::info("vfs: ramfs mounted on /; initrd \"%s\" (%u KiB): %u files, %u directories, "
              "%u bytes",
              name, archive.size() >> 10, result.m_files, result.m_directories, result.m_bytes);
}

// The real-time clock, read once for the boot log (ROADMAP 5.6).
void log_clock() {
    namespace rtc = valk::drivers::rtc;
    rtc::DateTime now;
    if (const rtc::Status status = rtc::read(now); status != rtc::Status::kOk) {
        valk::log::warn("rtc: %s; date unavailable", rtc::status_name(status));
        return;
    }
    valk::log::info("rtc: %u-%02u-%02u %02u:%02u:%02u (CMOS clock)", now.m_year, now.m_month,
                    now.m_day, now.m_hour, now.m_minute, now.m_second);
}

// The shell as a process of its own, a child of process 0, with one kernel
// thread (ROADMAP Day 5, 8.1). It needs the keyboard.
void start_shell(bool keyboard_ok) {
    using namespace valk;
    if (!keyboard_ok) {
        log::warn("shell: not started, no keyboard");
        return;
    }
    proc::ProcessId pid = 0;
    sched::ThreadId id = 0;
    if (const proc::Status status = proc::spawn("shell", &shell::main, nullptr, pid, id);
        status != proc::Status::kOk) {
        log::error("shell: not started: %s", proc::status_name(status));
        return;
    }
    log::info("sched: thread %u \"shell\" started in process %u; thread 0 becomes the idle thread",
              id, pid);
}

// The value of the first command-line word that starts with `prefix` ("ip="),
// or an empty view.
[[nodiscard]] StringView command_line_value(StringView prefix) {
    const StringView line = valk::boot::info().command_line();
    size_t start = 0;
    while (start < line.size()) {
        size_t end = start;
        while (end < line.size() && line[end] != ' ') {
            ++end;
        }
        const StringView word = line.substr(start, end - start);
        if (word.size() > prefix.size() && word.substr(0, prefix.size()) == prefix) {
            return word.substr(prefix.size(), word.size() - prefix.size());
        }
        start = end + 1;
    }
    return {};
}

// Whether the kernel command line has `word` as one of its space-separated words.
[[nodiscard]] bool command_line_has(StringView word) {
    const StringView line = valk::boot::info().command_line();
    size_t start = 0;
    while (start < line.size()) {
        size_t end = start;
        while (end < line.size() && line[end] != ' ') {
            ++end;
        }
        if (line.substr(start, end - start) == word) {
            return true;
        }
        start = end + 1;
    }
    return false;
}

// The network configuration from the command line (ROADMAP 12): ip=a.b.c.d/n
// with gw= and dns= gives the first Ethernet interface a static address;
// without ip=, every interface asks DHCP unless nodhcp is given.
[[nodiscard]] valk::net::Config network_config() {
    valk::net::Config config;
    config.m_dhcp = !command_line_has("nodhcp");
    uint32_t address = 0;
    uint32_t prefix = 0;
    const StringView ip = command_line_value("ip=");
    if (!ip.empty()) {
        if (valk::lib::parse_ipv4_prefix(ip, 24, address, prefix) && address != 0) {
            config.m_static = true;
            config.m_address = address;
            config.m_netmask = valk::lib::prefix_mask(prefix);
            static_cast<void>(valk::lib::parse_ipv4(command_line_value("gw="), config.m_gateway));
            static_cast<void>(valk::lib::parse_ipv4(command_line_value("dns="), config.m_dns));
        } else {
            valk::log::warn("net: ip=%s is not a.b.c.d/n; ignored", ip);
        }
    }
    return config;
}

// The ring-3 demonstrations, each only with its word on the kernel command
// line: "ring3demo" (ROADMAP 8.4), two flat programs, each a process of its
// own; "syscalldemo" (8.5A), eight programs that use the system calls, run one
// after another by the "syscall-demo" process; "userlibdemo" (8.5B), the C++
// applications built against the user-space library, run by the "app-demo"
// process; "elfdemo" (8.6), the ELF loader: executables from the initrd's
// /bin, run by the "elf-demo" process; "filedemo" (9.6), programs from /bin that
// use files, run by the "file-demo" process. Without any of them nothing runs in
// ring 3, and the boot is what it was.
void start_user_demos() {
    if (command_line_has("ring3demo")) {
        valk::user::start_demos();
    }
    if (command_line_has("syscalldemo")) {
        valk::syscall::start_demos();
    }
    if (command_line_has("userlibdemo")) {
        valk::syscall::start_app_demos();
    }
    if (command_line_has("elfdemo")) {
        valk::exec::start_demos();
    }
    if (command_line_has("filedemo")) {
        valk::syscall::start_file_demos();
    }
}

// The storage demonstrations, each only with its word on the kernel command
// line: "blkdemo" (ROADMAP 9.1), the "blk-demo" process exercises the
// registry, RAM disks, the request checks and volumes; "atademo" (9.2), the
// "ata-demo" process reads and writes the first ATA disk the probe found;
// "iodemo" (9.3), the "io-demo" process exercises the storage I/O manager and
// the partition registry; "fatdemo" (9.4), the "fat-demo" process exercises
// the FAT32 file system, its mounts and the file services.
void start_storage_demo() {
    if (command_line_has("blkdemo")) {
        valk::storage::start_demos();
    }
    if (command_line_has("atademo")) {
        valk::storage::start_ata_demo();
    }
    if (command_line_has("iodemo")) {
        valk::storage::start_io_demo();
    }
    if (command_line_has("fatdemo")) {
        valk::storage::start_fat32_demo();
    }
    // ROADMAP 11: the VirtIO block and AHCI drivers.
    if (command_line_has("diskdemo")) {
        valk::storage::start_disk_demo();
    }
}

// The PS/2 mouse on IRQ12 (ROADMAP 6.6). False, with the reason logged, if
// there is none: the desktop then works from the keyboard alone.
bool start_mouse() {
    namespace ps2 = valk::drivers::ps2;
    namespace irq = valk::irq;
    namespace log = valk::log;

    if (const ps2::MouseStatus status = mouse.init(); status != ps2::MouseStatus::kOk) {
        log::warn("mouse: %s, no pointer", ps2::status_name(status));
        static_cast<void>(valk::dev::set_state(mouse_device, valk::dev::State::kAbsent,
                                               ps2::status_name(status)));
        return false;
    }
    const irq::Status registered = irq::register_handler(irq::kMouse, &on_mouse_irq, &mouse);
    VALK_ASSERT(registered == irq::Status::kOk, "irq: the mouse line is taken");
    const irq::Status unmasked = irq::unmask(irq::kMouse);
    VALK_ASSERT(unmasked == irq::Status::kOk, "irq: cannot unmask the mouse line");
    log::info("mouse: PS/2 mouse on IRQ%u, %s", irq::kMouse,
              mouse.has_wheel() ? StringView{"with wheel"} : StringView{"3 buttons"});
    static_cast<void>(valk::dev::set_state(
        mouse_device, valk::dev::State::kBound,
        mouse.has_wheel() ? StringView{"IntelliMouse with wheel, 100 samples/s"}
                          : StringView{"3 buttons, 100 samples/s"},
        "ps2-mouse"));
    static_cast<void>(valk::dev::set_interrupt(mouse_device, valk::dev::InterruptMode::kIrq,
                                               irq::kMouse));
    return true;
}

// Without the desktop nothing reads the mouse: its line is masked again, so
// that its interrupts do not keep arriving for nothing.
void stop_mouse(bool mouse_ok) {
    if (!mouse_ok) {
        return;
    }
    const valk::irq::Status masked = valk::irq::mask(valk::irq::kMouse);
    VALK_ASSERT(masked == valk::irq::Status::kOk, "irq: cannot mask the mouse line");
    valk::log::info("mouse: line masked, the desktop did not start");
    static_cast<void>(valk::dev::set_state(mouse_device, valk::dev::State::kUnused,
                                           "line masked: the desktop did not start"));
    static_cast<void>(
        valk::dev::set_interrupt(mouse_device, valk::dev::InterruptMode::kNone, 12));
}

// Once the desktop has the display, a panic would be written into the
// terminal window, which nothing redraws any more: the console goes back to
// the whole framebuffer first.
void restore_console_on_panic() {
    if (framebuffer_screen.init(framebuffer)) {
        kernel_console.attach(framebuffer_screen);
    }
}

void desktop_reboot() {
    valk::sys::reboot();
}

void desktop_shutdown() {
    valk::sys::shutdown();
}

// The graphical desktop (ROADMAP Day 6) on the framebuffer, as the "desktop"
// thread; the console moves into its terminal window. Not on VGA text, nor
// with "nodesktop" on the kernel command line. Without it, the shell stays on
// the full-screen console as before. True if the desktop runs: its thread then
// reads the keyboard and passes the terminal its keys.
[[nodiscard]] bool start_desktop(bool on_framebuffer, bool keyboard_ok) {
    using namespace valk;
    if (!on_framebuffer) {
        log::info("desktop: not started, no framebuffer");
        return false;
    }
    if (command_line_has("nodesktop")) {
        log::info("desktop: not started (\"nodesktop\" on the command line)");
        return false;
    }
    const bool mouse_ok = start_mouse();

    gfx::desktop::Config config;
    config.m_keyboard = keyboard_ok ? &keyboard : nullptr;
    config.m_mouse = mouse_ok ? &mouse : nullptr;
    config.m_console = &kernel_console;
    config.m_terminal_keys = &services::deliver_key;
    config.m_terminal_resized = &services::console_resized;
    config.m_reboot = &desktop_reboot;
    config.m_shutdown = &desktop_shutdown;
    config.m_apps = lib::Span<const gfx::desktop::App>{kDesktopApps};
    if (const gfx::desktop::Status status = gfx::desktop::init(framebuffer, config);
        status != gfx::desktop::Status::kOk) {
        log::warn("desktop: %s; staying on the text console", gfx::desktop::status_name(status));
        stop_mouse(mouse_ok);
        return false;
    }
    const gfx::desktop::Info info = gfx::desktop::info();
    log::info("desktop: %dx%d, back buffer %u KiB, terminal %ux%u", info.m_width, info.m_height,
              info.m_back_buffer_bytes >> 10, info.m_terminal_columns, info.m_terminal_rows);

    sched::ThreadId id = 0;
    if (!sched::spawn("desktop", &gfx::desktop::run, nullptr, id)) {
        // The console is in a window nothing will draw: back to the screen.
        restore_console_on_panic();
        log::error("desktop: no memory for its thread; staying on the text console");
        stop_mouse(mouse_ok);
        return false;
    }
    core::set_panic_hook(&restore_console_on_panic);
    sched::set_exit_hook(&close_windows_of);
    return true;
}

// Banner lines are at most 78 characters, narrower than the screen: a full
// 80-column row wraps before its '\n' and would leave an empty row.
constexpr size_t kBannerWidth = 78;
constexpr StringView kBannerRule =
    "==============================================================================";
constexpr StringView kBannerIndent = "  ";
constexpr StringView kBannerName = valk::core::kOsName;
constexpr StringView kBannerVersionGap = " ";
// Chosen by pointer width, so the label stays right after the x86_64 migration
// (ARCHITECTURE.md §12) without an edit.
constexpr StringView kBannerMode =
    sizeof(void*) == 4 ? "x86, 32-bit protected mode" : "x86_64, 64-bit long mode";
constexpr StringView kBannerTagline =
    "  Experimental hobby operating system. Freestanding C++20, booted by GRUB 2.";
constexpr StringView kBannerSpaces =
    "                                                                              ";

constexpr size_t kBannerTitleWidth =
    kBannerIndent.size() + kBannerName.size() + kBannerVersionGap.size() +
    valk::core::kOsVersion.size() + kBannerMode.size();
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
    log::write(kBannerVersionGap);
    log::write(valk::core::kOsVersion);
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

    // 3. The console: on the framebuffer when GRUB granted the mode that the
    //    Multiboot2 header asks for, otherwise on the VGA text display
    //    (ROADMAP 3.4, 3.6). The serial log is the same either way.
    mm::VirtAddr screen_base;
    const StringView framebuffer_problem = attach_framebuffer_console(screen_base);
    const bool on_framebuffer = framebuffer_problem.empty();
    if (!on_framebuffer) {
        screen_base = attach_vga_console();
    }
    attach_sink(console_sink);

    // 4. The banner and the boot log, on serial and the screen.
    print_banner();
    log::info("%s", serial_ok ? kSerialReady : kSerialMissing);
    if (on_framebuffer) {
        log::info("fb: %ux%u, %u bpp, pitch %u, at phys 0x%08X, virt 0x%08X; console %ux%u",
                  framebuffer.width(), framebuffer.height(), framebuffer.bpp(),
                  framebuffer.pitch(), boot::info().framebuffer().m_address.value(),
                  screen_base.value(), framebuffer_screen.columns(), framebuffer_screen.rows());
    } else {
        log::warn("fb: %s, console on VGA text", framebuffer_problem);
        if (boot::info().firmware() == boot::Firmware::kUefi) {
            // UEFI machines need not decode the legacy VGA text buffer at all.
            log::warn("vga: booted by UEFI firmware, the VGA text screen may not show; "
                      "the log is on serial");
        }
        log::info("vga: %ux%u text, buffer at phys 0x%08X, virt 0x%08X", drivers::vga::kColumns,
                  drivers::vga::kRows, drivers::vga::kTextBufferPhys.value(),
                  screen_base.value());
    }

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

    // 8. Memory (ROADMAP 4.1, 4.5, 4.6; ARCHITECTURE.md §4): the frame
    //    allocator from the memory map, the kernel's own page tables (the
    //    identity map ends here), then the heap on top of both.
    start_memory();

    // 9. The PIT on IRQ0 at timer::kTickHz; ticks count from the sti (ROADMAP 4.2).
    timer::init();
    const uint64_t millihz = timer::frequency_millihz();
    log::info("timer: PIT channel 0 on IRQ%u, divisor %u, %u.%03u Hz", irq::kTimer,
              timer::divisor(), millihz / 1000, millihz % 1000);

    // 9b. Hardware discovery (ROADMAP 10.1-10.6, ARCHITECTURE.md §3, §7): the
    //     ACPI tables, which locate the APICs and the ECAM window; the local
    //     APIC in virtual-wire mode, for MSI; PCI configuration access and the
    //     enumeration of every bus; the ACPI fixed hardware: ACPI mode, the SCI
    //     on its PIC line, the power button. Interrupts stay off.
    start_hardware_discovery();
    if (command_line_has("nomsi")) {
        pci::set_message_interrupts_allowed(false);
        log::info("pci: \"nomsi\" on the command line: PCI functions get INTx only");
    }

    // 10. The PS/2 keyboard on IRQ1, its line unmasked; interrupts stay off
    //     until the scheduler starts (ROADMAP 3.1).
    const bool keyboard_ok = start_keyboard();

    // 11. The block device registry (ROADMAP 9.1); the ATA PIO driver probes the
    //     two legacy IDE channels and registers each ATA disk (9.2; its waits
    //     use the PIT's counter, since interrupts are still off; "ataro" makes
    //     the disks read-only). The partition registry reads each disk's MBR
    //     and registers its primary partitions as devices (9.3; through the
    //     storage I/O manager, which never waits here: nothing else runs yet).
    //     RAM disks are made on demand. Then the root file system, filled from
    //     the initrd (ROADMAP 5.5), and every FAT32 volume found on a device,
    //     mounted on /mnt/<device> (9.4).
    storage::init();
    log::info("storage: block device registry ready, %u slots", storage::kMaxDevices);
    storage::start_ata(command_line_has("ataro"));
    log::info("partitions: %u disks scanned", storage::scan_all());
    start_filesystem();
    fs::mount_all();

    // 12. The real-time clock (ROADMAP 5.6).
    log_clock();

    // 12a. The network stack (ROADMAP 12): the packet pool and the loopback
    //      interface, before the NIC drivers attach and register their
    //      interfaces; ip=, gw=, dns= and nodhcp on the command line.
    net::init(network_config());

    // 12b. The central device registry and the driver framework (ROADMAP 10.7,
    //      10.8): every device found so far, and the PCI drivers bound.
    start_device_registry(serial_ok, keyboard_ok, on_framebuffer);

    // 13. Processes and threads (ROADMAP 8.1, 5.7): the process table with
    //     process 0, the kernel; kmain becomes thread 0, its first thread; and
    //     the system services start on the console, the terminal and the
    //     keyboard (5.1).
    proc::init();
    log::info("proc: process table, %u slots; process 0 \"kernel\" on the kernel's page tables, "
              "every other process on a private PML4",
              proc::kMaxProcesses);
    sched::init();
    services::init(services::Devices{&kernel_console, &::terminal,
                                     keyboard_ok ? &keyboard : nullptr});
    services::register_programs(kPrograms);
    log::info("sched: round-robin, %u ms quantum; services ready", sched::kQuantumTicks * 1000 /
                                                                     timer::kTickHz);
    // Ring 3 (ROADMAP 8.4): the handler for a program's exceptions. Then the
    // system calls (8.5A): INT 0x80 and, where the CPU has it, SYSCALL. Nothing
    // runs in ring 3 unless something starts it.
    user::init();
    syscall::init();
    log::info("user: ring 3 ready; %u system calls through INT 0x%X%s, kernel stacks through "
              "the TSS's RSP0",
              syscall::kCallCount, intr::kSystemCall,
              intr::syscall_instruction_enabled() ? " and SYSCALL" : " (no SYSCALL in this CPU)");

    // The ACPI event thread (ROADMAP 10.6): the power button shuts the system
    // down cleanly. It runs once the scheduler does.
    acpi::power::set_power_button_handler(&on_power_button);
    if (acpi::power::start_event_thread()) {
        log::info("acpi: event thread started; the power button shuts down");
    } else if (acpi::power::info().m_sci_handled) {
        log::error("acpi: no memory for the event thread; the power button does nothing");
    }
    // The drivers' start(), which needs interrupts (ROADMAP 10.7).
    if (!dev::start_late_thread()) {
        log::error("dev: no memory for the \"devices\" thread; the drivers' start() does not run");
    }
    // The network thread (ROADMAP 12): frames, ARP, DHCP, TCP timers.
    if (net::ready() && !net::start()) {
        log::error("net: no memory for the \"net\" thread; networking does not run");
    }

    log::info("kmain: initialization complete");
    log::flush();
    // With QEMU's isa-debug-exit device (the boot tests) QEMU ends here, exit
    // status 33. Without it (`make run`, real hardware) the call returns.
    drivers::qemu_debug_exit(drivers::DebugExitCode::kSuccess);

    // 14. The desktop, which takes the framebuffer, the mouse and the keyboard
    //     and moves the console into its terminal window (ROADMAP Day 6); the
    //     shell thread; then thread 0 becomes the idle thread and the scheduler
    //     runs (the first code with interrupts on). After the debug exit, so
    //     the boot tests end before any of it.
    // Without the desktop a thread of its own reads the keyboard (ROADMAP 9.7.4).
    const bool desktop_ok = start_desktop(on_framebuffer, keyboard_ok);
    const bool input_ok =
        keyboard_ok && (desktop_ok || services::start_input_thread());
    if (keyboard_ok && !input_ok) {
        log::error("kbd: no memory for the input thread, no keyboard input");
    }
    start_shell(input_ok);
    start_user_demos();
    start_storage_demo();
    sched::run_idle();
}
