// The system drivers and the driver table (ROADMAP 10.7). The system drivers
// take the PCI functions the kernel already drives by other means and say how:
// the chipset's bridges, the IDE controller (the ATA PIO driver of ROADMAP 9.2
// on its legacy ports), the display controller (the boot framebuffer, ROADMAP
// 3.2) and the ACPI power-management function (ROADMAP 10.6). Each checks the
// function before it claims it: an IDE controller in native-PCI mode, or a
// display controller without the framebuffer, is refused. None of them can
// detach: the kernel cannot let go of these devices while it runs.

#include <stddef.h>
#include <stdint.h>

#include "acpi/acpi.hpp"
#include "acpi/tables.hpp"
#include "boot/boot_info.hpp"
#include "core/assert.hpp"
#include "devices/manager.hpp"
#include "devices_internal.hpp"
#include "drivers/ahci.hpp"
#include "drivers/block_device.hpp"
#include "drivers/driver.hpp"
#include "drivers/e1000.hpp"
#include "drivers/edu.hpp"
#include "drivers/virtio_blk.hpp"
#include "lib/fixed_string.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "pci/config.hpp"
#include "pci/ids.hpp"
#include "pci/pci.hpp"
#include "storage/registry.hpp"

namespace valk::dev {

namespace {

using drivers::DeviceClass;
using drivers::PciDevice;
using drivers::PciMatch;
using drivers::Status;

constexpr uint16_t kAny = drivers::kAny;

// ---- Bridges ------------------------------------------------------------------------------

constexpr PciMatch kHostBridges[] = {{kAny, kAny, pci::kClassBridge, pci::kSubclassHostBridge}};

class HostBridgeDriver final : public drivers::Driver {
public:
    constexpr HostBridgeDriver()
        : Driver("host-bridge", "PCI host bridge", DeviceClass::kSystem,
                 lib::Span<const PciMatch>{kHostBridges}) {}

    Status attach(PciDevice& device) override {
        lib::FixedString<kMaxStatusText> text;
        text.format("PCI root; configuration through %s",
                    pci::access() == pci::Access::kEcam ? lib::StringView{"ECAM"}
                                                        : lib::StringView{"mechanism #1"});
        device.set_status(text.view());
        return Status::kOk;
    }
};

constexpr PciMatch kIsaBridges[] = {{kAny, kAny, pci::kClassBridge, pci::kSubclassIsaBridge}};

class IsaBridgeDriver final : public drivers::Driver {
public:
    constexpr IsaBridgeDriver()
        : Driver("isa-bridge", "PCI-to-ISA (LPC) bridge", DeviceClass::kBridge,
                 lib::Span<const PciMatch>{kIsaBridges}) {}

    Status attach(PciDevice& device) override {
        lib::FixedString<kMaxStatusText> text;
        text.append("legacy devices: PIC, PIT, RTC, PS/2, COM1");
        // The ICH9 LPC bridge also holds the ACPI registers (PMBASE, 0x40).
        const drivers::PciIdentity& id = device.identity();
        if (id.m_vendor == pci::kVendorIntel && id.m_device == 0x2918) {
            text.append_format("; ACPI at 0x%X", device.read32(0x40) & 0xFF80u);
        }
        device.set_status(text.view());
        return Status::kOk;
    }
};

constexpr PciMatch kPciBridges[] = {{kAny, kAny, pci::kClassBridge, pci::kSubclassPciBridge}};

class PciBridgeDriver final : public drivers::Driver {
public:
    constexpr PciBridgeDriver()
        : Driver("pci-bridge", "PCI-to-PCI bridge", DeviceClass::kBridge,
                 lib::Span<const PciMatch>{kPciBridges}) {}

    Status attach(PciDevice& device) override {
        const uint8_t secondary = device.read8(pci::kSecondaryBus);
        if (secondary == 0) {
            device.set_status("no bus numbers from the firmware: its buses are not scanned");
            return Status::kNotSupported;
        }
        lib::FixedString<kMaxStatusText> text;
        text.format("forwards buses %02X-%02X", secondary, device.read8(pci::kSubordinateBus));
        device.set_status(text.view());
        return Status::kOk;
    }
};

// The PIIX4's ACPI function (QEMU's i440FX machine): its PM I/O base (PMBA,
// register 0x40, bits 6-15) should be where the FADT puts PM1a.
constexpr PciMatch kAcpiFunctions[] = {{pci::kVendorIntel, 0x7113}};

class AcpiFunctionDriver final : public drivers::Driver {
public:
    constexpr AcpiFunctionDriver()
        : Driver("acpi", "ACPI power-management function", DeviceClass::kPower,
                 lib::Span<const PciMatch>{kAcpiFunctions}) {}

    Status attach(PciDevice& device) override {
        const uint32_t base = device.read32(0x40) & 0xFFC0u;
        const acpi::Fadt* const fadt = acpi::fadt();
        const bool agrees = fadt != nullptr && fadt->m_pm1a_event.m_address == base;
        lib::FixedString<kMaxStatusText> text;
        text.format("PM registers at 0x%X%s", base,
                    agrees ? lib::StringView{", as the FADT says (see acpipm)"}
                           : lib::StringView{", not where the FADT says"});
        device.set_status(text.view());
        return Status::kOk;
    }
};

// ---- IDE: the ATA PIO driver's controller --------------------------------------------------

constexpr PciMatch kIdeControllers[] = {{kAny, kAny, pci::kClassMassStorage, pci::kSubclassIde}};

class IdeDriver final : public drivers::Driver {
public:
    constexpr IdeDriver()
        : Driver("ata", "ATA/IDE PIO on the legacy ports", DeviceClass::kStorage,
                 lib::Span<const PciMatch>{kIdeControllers}) {}

    Status attach(PciDevice& device) override {
        const uint8_t interface = device.identity().m_prog_if;
        if ((interface & (pci::kIdePrimaryNative | pci::kIdeSecondaryNative)) != 0) {
            device.set_status("native-PCI mode: the ATA driver uses the legacy ports only");
            return Status::kNotSupported;
        }
        // Which disks the ATA driver found (ROADMAP 9.2).
        lib::FixedString<kMaxStatusText> text;
        text.append("legacy ports 0x1F0/0x170, polled; disks:");
        size_t disks = 0;
        for (size_t i = 0; i < storage::device_count(); ++i) {
            storage::DeviceEntry entry;
            if (storage::device_at(i, entry) && entry.m_device != nullptr &&
                entry.m_device->info().m_kind == drivers::block::Kind::kAtaPio) {
                text.append(" ");
                text.append(entry.m_name.view());
                ++disks;
            }
        }
        if (disks == 0) {
            text.append(" none");
        }
        device.set_status(text.view());
        return Status::kOk;
    }
};

// ---- Display: the boot framebuffer -----------------------------------------------------------

constexpr PciMatch kDisplays[] = {{kAny, kAny, pci::kClassDisplay}};

class DisplayDriver final : public drivers::Driver {
public:
    constexpr DisplayDriver()
        : Driver("framebuffer", "the boot framebuffer (linear, set by GRUB)",
                 DeviceClass::kDisplay, lib::Span<const PciMatch>{kDisplays}) {}

    Status attach(PciDevice& device) override {
        const boot::BootInfo& info = boot::info();
        lib::FixedString<kMaxStatusText> text;
        if (info.has_framebuffer() && info.framebuffer().m_type == boot::FramebufferType::kRgb) {
            const uint64_t address = info.framebuffer().m_address.value();
            for (uint8_t bar = 0; bar < pci::kEndpointBarCount; ++bar) {
                drivers::BarMapping mapping;
                if (device.map_bar(bar, mapping) != Status::kOk ||
                    mapping.m_type != drivers::BarType::kMemory ||
                    address < mapping.m_bus_address ||
                    address - mapping.m_bus_address >= mapping.m_size) {
                    continue;
                }
                text.format("%ux%u, %u bpp framebuffer in BAR%u: console and desktop",
                            info.framebuffer().m_width, info.framebuffer().m_height,
                            info.framebuffer().m_bpp, bar);
                device.set_status(text.view());
                return Status::kOk;
            }
            device.set_status("the boot framebuffer is not in its BARs");
            return Status::kNotSupported;
        }
        // No framebuffer: the console is on VGA text, which a VGA controller decodes.
        if (device.identity().m_subclass == pci::kSubclassVga && device.identity().m_prog_if == 0) {
            device.set_status("VGA text mode, 80x25: the console");
            return Status::kOk;
        }
        device.set_status("no display driver for it");
        return Status::kNotSupported;
    }
};

constinit HostBridgeDriver host_bridge_driver;
constinit IsaBridgeDriver isa_bridge_driver;
constinit PciBridgeDriver pci_bridge_driver;
constinit AcpiFunctionDriver acpi_function_driver;
constinit IdeDriver ide_driver;
constinit DisplayDriver display_driver;

}  // namespace

// The order in which drivers are offered a device: specific ones (by vendor and
// device) before those that take a whole class.
size_t driver_count() {
    return 10;
}

drivers::Driver& driver_at(size_t index) {
    switch (index) {
    case 0:
        return drivers::edu::driver();
    case 1:
        return drivers::virtio_blk::driver();  // ROADMAP 11.5
    case 2:
        return drivers::e1000::driver();  // ROADMAP 12.3: 8086:100E, 8086:100F
    case 3:
        return acpi_function_driver;
    case 4:
        return drivers::ahci::driver();  // ROADMAP 11.8, by class 01:06:01
    case 5:
        return host_bridge_driver;
    case 6:
        return isa_bridge_driver;
    case 7:
        return pci_bridge_driver;
    case 8:
        return ide_driver;
    case 9:
        return display_driver;
    default:
        break;
    }
    VALK_ASSERT(false, "dev: no such driver");
    return display_driver;
}

lib::StringView no_driver_text(uint8_t class_code, uint8_t subclass, uint8_t prog_if) {
    switch (class_code) {
    case pci::kClassMassStorage:
        if (subclass == pci::kSubclassSata && prog_if != pci::kProgIfAhci) {
            return "SATA controller not in AHCI mode: not supported";
        }
        if (subclass == pci::kSubclassNvm) {
            return "no NVMe driver yet";
        }
        return "no driver for this storage controller";
    case pci::kClassNetwork:
        return "no driver for this network controller (e1000 only)";
    case pci::kClassDisplay:
        return "no display driver: the boot framebuffer is used";
    case pci::kClassMultimedia:
        return subclass == pci::kSubclassHdAudio || subclass == pci::kSubclassAudio
                   ? lib::StringView{"no audio driver yet"}
                   : lib::StringView{"no multimedia driver"};
    case pci::kClassSerialBus:
        if (subclass == pci::kSubclassUsb) {
            return "no USB host controller driver yet";
        }
        if (subclass == pci::kSubclassSmbus) {
            return "no SMBus driver";
        }
        return "no driver for this bus";
    case pci::kClassBridge:
        return "no driver: nothing behind it needs one";
    default:
        return "no driver";
    }
}

}  // namespace valk::dev
