// System Information (ROADMAP 9.8, include/systeminfo/systeminfo.hpp): two
// columns of labelled values, read again from the services once a second;
// since ROADMAP 10.10 with what hardware discovery found.

#include "systeminfo/systeminfo.hpp"

#include <stddef.h>
#include <stdint.h>

#include "apps/ui.hpp"
#include "lib/fixed_string.hpp"
#include "lib/string_view.hpp"
#include "sys/fs.hpp"
#include "sys/gui.hpp"
#include "sys/hardware.hpp"
#include "sys/process.hpp"
#include "sys/storage.hpp"
#include "sys/system.hpp"
#include "sys/types.hpp"

namespace valk::systeminfo {

namespace {

using namespace apps::ui;

constexpr uint64_t kRefreshMs = 1000;
constexpr uint64_t kPollMs = 50;
constexpr int32_t kLabelColumns = 11;

// Writes labelled rows down one column.
class Column {
public:
    Column(Window window, int32_t x, int32_t y, int32_t width)
        : m_window(window), m_x(x), m_y(y), m_width(width) {}

    void heading(lib::StringView title) {
        if (m_y > kMargin) {
            m_y += 6;
        }
        text(m_window, m_x, m_y, title, kAccentHover);
        drawn(sys::gui::draw_line(m_window, m_x, m_y + kGlyphHeight + 2, m_x + m_width,
                                  m_y + kGlyphHeight + 2, kPanelEdge));
        m_y += kLine + 2;
    }

    void row(lib::StringView label, lib::StringView value, Color color = kText) {
        text(m_window, m_x, m_y, label, kDim);
        const int32_t value_x = m_x + kLabelColumns * kGlyphWidth;
        text(m_window, value_x, m_y, fit(value, m_x + m_width - value_x), color);
        m_y += kLine;
    }

    // A value that runs over the whole width, on a row of its own.
    void line(lib::StringView value, Color color = kText) {
        text(m_window, m_x, m_y, fit(value, m_width), color);
        m_y += kLine;
    }

private:
    Window m_window;
    int32_t m_x;
    int32_t m_y;
    int32_t m_width;
};

void draw_system(Column& c) {
    c.heading("System");
    sys::VersionInfo version;
    if (sys::version(version) == sys::Status::kOk) {
        c.row("Name", view_of(version.m_name, sizeof(version.m_name)));
        c.row("Version", view_of(version.m_version, sizeof(version.m_version)));
        c.row("Mode", view_of(version.m_architecture, sizeof(version.m_architecture)));
        c.row("Compiler", view_of(version.m_compiler, sizeof(version.m_compiler)));
        c.row("Built", view_of(version.m_build_date, sizeof(version.m_build_date)));
        c.row("Firmware", view_of(version.m_firmware, sizeof(version.m_firmware)));
    }
    lib::FixedString<48> value;
    const uint64_t seconds = sys::uptime_ms() / 1000;
    value.format("%u:%02u:%02u", seconds / 3600, seconds / 60 % 60, seconds % 60);
    c.row("Uptime", value.view());
    sys::DateTime now;
    if (sys::date_time(now) == sys::Status::kOk) {
        value.format("%04u-%02u-%02u %02u:%02u:%02u (RTC)", now.m_year, now.m_month, now.m_day,
                     now.m_hour, now.m_minute, now.m_second);
        c.row("Clock", value.view());
    }
}

void draw_processor(Column& c) {
    c.heading("Processor");
    sys::CpuInfo cpu;
    if (sys::cpu_info(cpu) != sys::Status::kOk) {
        c.line("unavailable", kDim);
        return;
    }
    c.row("Vendor", view_of(cpu.m_vendor, sizeof(cpu.m_vendor)));
    const lib::StringView brand = view_of(cpu.m_brand, sizeof(cpu.m_brand));
    if (!brand.empty()) {
        c.row("Model", brand);
    }
    lib::FixedString<64> value;
    value.format("family %u, model %u, stepping %u", cpu.m_family, cpu.m_model, cpu.m_stepping);
    c.row("Signature", value.view());
    struct Feature {
        uint32_t m_bit;
        lib::StringView m_name;
    };
    constexpr Feature kFeatures[] = {
        {sys::kCpuLongMode, "LM"}, {sys::kCpuNx, "NX"},     {sys::kCpuPae, "PAE"},
        {sys::kCpuApic, "APIC"},   {sys::kCpuTsc, "TSC"},   {sys::kCpuSse2, "SSE2"},
        {sys::kCpuSse3, "SSE3"},   {sys::kCpuX2Apic, "x2APIC"}, {sys::kCpuRdrand, "RDRAND"},
        {sys::kCpuPage1G, "1G"},   {sys::kCpuHypervisor, "VM"},
    };
    lib::FixedString<96> list;
    for (const Feature& feature : kFeatures) {
        if ((cpu.m_features & feature.m_bit) != 0) {
            list.append(feature.m_name);
            list.append(" ");
        }
    }
    c.row("Features", list.view());
}

// ROADMAP 10.10: what hardware discovery found (sys/hardware.hpp). The Device
// Manager has the details.
void draw_hardware(Column& c) {
    c.heading("Hardware");
    sys::HardwareSummary h;
    if (sys::hardware_summary(h) != sys::Status::kOk) {
        c.line("unavailable", kDim);
        return;
    }
    lib::FixedString<96> value;
    if ((h.m_flags & sys::kHardwareAcpi) != 0) {
        value.format("%s, OEM \"%s\", %u tables", h.m_acpi_revision >= 2 ? "2.0+" : "1.0",
                     view_of(h.m_acpi_oem, sizeof(h.m_acpi_oem)), h.m_acpi_tables);
        c.row("ACPI", value.view());
    } else {
        c.row("ACPI", "no tables", kDim);
    }
    value.format("%u of %u enabled; one used", h.m_cpus_enabled, h.m_cpus);
    c.row("CPUs", value.view());
    if ((h.m_flags & sys::kHardwareLocalApic) != 0) {
        value.format("8259 PICs, local APIC; MSI %u/%u", h.m_msi_vectors_used,
                     h.m_msi_vectors_total);
    } else {
        value.format("8259 PICs; no MSI");
    }
    c.row("Interrupts", value.view());
    value.format("%u functions, %s", h.m_pci_functions,
                 (h.m_flags & sys::kHardwareEcam) != 0 ? "ECAM" : "mechanism #1");
    c.row("PCI", value.view());
    value.format("%u: %u bound, %u without a driver", h.m_devices, h.m_bound, h.m_no_driver);
    c.row("Devices", value.view(), h.m_failed == 0 ? kText : kError);
    value.format("%s%s%s",
                 (h.m_flags & sys::kHardwareSoftOff) != 0 ? "ACPI S5 soft-off" : "emulator ports",
                 (h.m_flags & sys::kHardwarePowerButton) != 0 ? ", power button" : "",
                 (h.m_flags & sys::kHardwareResetRegister) != 0 ? ", reset register" : "");
    c.row("Power", value.view());
}

void draw_memory(Column& c) {
    c.heading("Memory");
    sys::MemoryInfo memory;
    if (sys::memory_info(memory) != sys::Status::kOk) {
        c.line("unavailable", kDim);
        return;
    }
    lib::FixedString<64> value;
    const uint64_t used = memory.m_managed_bytes - memory.m_free_bytes;
    value.format("%u MiB used of %u MiB", used >> 20, memory.m_managed_bytes >> 20);
    c.row("RAM", value.view());
    value.format("%u MiB", memory.m_free_bytes >> 20);
    c.row("Free", value.view(), kGood);
    value.format("%u KiB of %u KiB, %u blocks", memory.m_heap_used_bytes >> 10,
                 memory.m_heap_mapped_bytes >> 10, memory.m_heap_allocations);
    c.row("Heap", value.view());
    value.format("%u bytes", memory.m_page_size);
    c.row("Page size", value.view());
}

void draw_display(Column& c) {
    c.heading("Display and input");
    int32_t width = 0;
    int32_t height = 0;
    lib::FixedString<64> value;
    if (sys::gui::screen_size(width, height) == sys::Status::kOk) {
        value.format("%u x %u, 32-bit colour", width, height);
        c.row("Screen", value.view());
    }
    value.format("%s", sys::gui::wallpaper_name(sys::gui::wallpaper()));
    c.row("Wallpaper", value.view());
    c.row("Input", "PS/2 keyboard and mouse");
}

void draw_storage(Column& c) {
    c.heading("Storage");
    lib::FixedString<96> value;
    for (size_t i = 0; i < sys::block_device_count(); ++i) {
        sys::BlockDeviceInfo device;
        if (sys::block_device_info(i, device) != sys::Status::kOk) {
            break;
        }
        const uint64_t bytes = device.m_sector_count * device.m_sector_size;
        // ROADMAP 11: the VirtIO and SATA disks (and their partitions) by DMA.
        value.format("%-8s %5u MiB  %s%s", view_of(device.m_name, sizeof(device.m_name)),
                     bytes >> 20, view_of(device.m_kind, sizeof(device.m_kind)),
                     device.m_dma ? lib::StringView{device.m_interrupts ? ", DMA + IRQ" : ", DMA"}
                                  : lib::StringView{});
        c.line(value.view());
    }
    for (size_t i = 0;; ++i) {
        sys::MountInfo mount;
        if (sys::mount_info(i, mount) != sys::Status::kOk) {
            break;
        }
        if (mount.m_has_capacity) {
            value.format("%-14s %-5s %u/%u MiB free%s", view_of(mount.m_path, sizeof(mount.m_path)),
                         view_of(mount.m_type, sizeof(mount.m_type)), mount.m_free_bytes >> 20,
                         mount.m_total_bytes >> 20, mount.m_read_only ? " (ro)" : "");
        } else {
            value.format("%-14s %-5s %u KiB in files", view_of(mount.m_path, sizeof(mount.m_path)),
                         view_of(mount.m_type, sizeof(mount.m_type)), mount.m_used_bytes >> 10);
        }
        c.line(value.view(), kDim);
    }
}

void draw_threads(Column& c) {
    c.heading("Processes");
    size_t threads = 0;
    size_t user = 0;
    sys::ThreadInfo thread;
    while (sys::thread_info(threads, thread) == sys::Status::kOk) {
        user += thread.m_user ? 1 : 0;
        ++threads;
    }
    lib::FixedString<64> value;
    value.format("%u threads, %u of them in ring 3", threads, user);
    c.row("Threads", value.view());
}

void redraw(Window window) {
    int32_t width = 0;
    int32_t height = 0;
    if (sys::gui::client_size(window, width, height) != sys::Status::kOk) {
        return;
    }
    fill(window, Rect{0, 0, width, height}, kBackground);
    const int32_t column_width = (width - 3 * kMargin) / 2;
    Column left{window, kMargin, kMargin, column_width};
    draw_system(left);
    draw_processor(left);
    draw_hardware(left);
    Column right{window, 2 * kMargin + column_width, kMargin, column_width};
    draw_memory(right);
    draw_display(right);
    draw_storage(right);
    draw_threads(right);
    drawn(sys::gui::present(window));
}

}  // namespace

void main(void*) {
    sys::gui::WindowSpec spec;
    sys::copy_string("System Information", spec.m_title);
    spec.m_width = 760;
    spec.m_height = 520;  // ROADMAP 10.10: room for the hardware rows
    spec.m_flags = sys::gui::kClosable | sys::gui::kMinimizable | sys::gui::kResizable;
    spec.m_background = kBackground;
    spec.m_icon = sys::gui::Icon::kSystemInfo;
    Window window = sys::gui::kNoWindow;
    if (sys::gui::create_window(spec, window) != sys::Status::kOk) {
        return;
    }
    redraw(window);
    uint64_t next = sys::uptime_ms() + kRefreshMs;
    for (;;) {
        sys::gui::Event event;
        sys::Status status = sys::Status::kOk;
        while ((status = sys::gui::poll_event(window, event)) == sys::Status::kOk) {
            if (event.m_type == sys::gui::EventType::kClose ||
                (event.m_type == sys::gui::EventType::kKey && event.m_pressed &&
                 event.m_key == sys::gui::Key::kEscape)) {
                drawn(sys::gui::destroy_window(window));
                return;
            }
            if (event.m_type == sys::gui::EventType::kResize) {
                redraw(window);
            }
        }
        if (status == sys::Status::kBadHandle) {
            return;  // the window is gone
        }
        if (sys::uptime_ms() >= next) {
            next = sys::uptime_ms() + kRefreshMs;
            redraw(window);
        }
        sys::sleep_ms(kPollMs);
    }
}

}  // namespace valk::systeminfo
