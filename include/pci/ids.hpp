#pragma once

// Names for PCI functions (ROADMAP 10.3): what a class code means, who a vendor
// is, and the model of the devices QEMU and common PCs present. constexpr
// tables with no hardware access; kernel/pci/pci_checks.cpp checks them.
//
// Class codes: PCI Code and ID Assignment Specification 1.11. Vendor and device
// names: the vendors' documentation, as the public PCI ID lists record it. A
// device missing here is still listed, by its class and its numbers; the tables
// name, they do not decide what a driver supports (that is the driver's match
// table, ARCHITECTURE.md §7).

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"

namespace valk::pci {

// ---- Classes ----------------------------------------------------------------------------

inline constexpr uint8_t kClassUnclassified = 0x00;
inline constexpr uint8_t kClassMassStorage = 0x01;
inline constexpr uint8_t kClassNetwork = 0x02;
inline constexpr uint8_t kClassDisplay = 0x03;
inline constexpr uint8_t kClassMultimedia = 0x04;
inline constexpr uint8_t kClassMemory = 0x05;
inline constexpr uint8_t kClassBridge = 0x06;
inline constexpr uint8_t kClassCommunication = 0x07;
inline constexpr uint8_t kClassSystem = 0x08;
inline constexpr uint8_t kClassInput = 0x09;
inline constexpr uint8_t kClassDocking = 0x0A;
inline constexpr uint8_t kClassProcessor = 0x0B;
inline constexpr uint8_t kClassSerialBus = 0x0C;
inline constexpr uint8_t kClassWireless = 0x0D;

// Subclasses the kernel names in code.
inline constexpr uint8_t kSubclassIde = 0x01;
inline constexpr uint8_t kSubclassSata = 0x06;
inline constexpr uint8_t kSubclassNvm = 0x08;
inline constexpr uint8_t kSubclassEthernet = 0x00;
inline constexpr uint8_t kSubclassVga = 0x00;
inline constexpr uint8_t kSubclassAudio = 0x01;
inline constexpr uint8_t kSubclassHdAudio = 0x03;
inline constexpr uint8_t kSubclassHostBridge = 0x00;
inline constexpr uint8_t kSubclassIsaBridge = 0x01;
inline constexpr uint8_t kSubclassPciBridge = 0x04;
inline constexpr uint8_t kSubclassOtherBridge = 0x80;
inline constexpr uint8_t kSubclassUsb = 0x03;
inline constexpr uint8_t kSubclassSmbus = 0x05;

// Programming interfaces the kernel names in code.
inline constexpr uint8_t kProgIfAhci = 0x01;
inline constexpr uint8_t kProgIfNvme = 0x02;
inline constexpr uint8_t kProgIfUhci = 0x00;
inline constexpr uint8_t kProgIfOhci = 0x10;
inline constexpr uint8_t kProgIfEhci = 0x20;
inline constexpr uint8_t kProgIfXhci = 0x30;

// IDE programming interface (PCI IDE Controller Specification 1.0): for each
// channel, whether it runs in native-PCI mode (its BARs) instead of the legacy
// ports, and whether that mode can be switched; bit 7, bus-master DMA.
inline constexpr uint8_t kIdePrimaryNative = 1u << 0;
inline constexpr uint8_t kIdePrimarySwitchable = 1u << 1;
inline constexpr uint8_t kIdeSecondaryNative = 1u << 2;
inline constexpr uint8_t kIdeSecondarySwitchable = 1u << 3;
inline constexpr uint8_t kIdeBusMaster = 1u << 7;

struct ClassName {
    uint8_t m_class;
    uint8_t m_subclass;  // 0xFF in an entry: the class as a whole
    lib::StringView m_name;
};

inline constexpr uint8_t kAnySubclass = 0xFF;

inline constexpr ClassName kClassNames[] = {
    {0x00, 0x00, "Unclassified device"},
    {0x00, 0x01, "VGA-compatible unclassified device"},
    {0x00, kAnySubclass, "Unclassified device"},
    {0x01, 0x00, "SCSI controller"},
    {0x01, 0x01, "IDE controller"},
    {0x01, 0x02, "Floppy controller"},
    {0x01, 0x04, "RAID controller"},
    {0x01, 0x05, "ATA controller"},
    {0x01, 0x06, "SATA controller"},
    {0x01, 0x07, "SAS controller"},
    {0x01, 0x08, "Non-volatile memory controller"},
    {0x01, kAnySubclass, "Mass storage controller"},
    {0x02, 0x00, "Ethernet controller"},
    {0x02, 0x80, "Network controller"},
    {0x02, kAnySubclass, "Network controller"},
    {0x03, 0x00, "VGA-compatible controller"},
    {0x03, 0x01, "XGA controller"},
    {0x03, 0x02, "3D controller"},
    {0x03, kAnySubclass, "Display controller"},
    {0x04, 0x00, "Video device"},
    {0x04, 0x01, "Audio device"},
    {0x04, 0x03, "HD Audio controller"},
    {0x04, kAnySubclass, "Multimedia controller"},
    {0x05, 0x00, "RAM controller"},
    {0x05, kAnySubclass, "Memory controller"},
    {0x06, 0x00, "Host bridge"},
    {0x06, 0x01, "ISA bridge"},
    {0x06, 0x04, "PCI-to-PCI bridge"},
    {0x06, 0x07, "CardBus bridge"},
    {0x06, 0x80, "Bridge"},
    {0x06, kAnySubclass, "Bridge"},
    {0x07, 0x00, "Serial controller"},
    {0x07, 0x01, "Parallel controller"},
    {0x07, kAnySubclass, "Communication controller"},
    {0x08, 0x00, "Interrupt controller"},
    {0x08, 0x02, "Timer"},
    {0x08, 0x03, "RTC controller"},
    {0x08, 0x05, "SD host controller"},
    {0x08, 0x06, "IOMMU"},
    {0x08, kAnySubclass, "System peripheral"},
    {0x09, 0x00, "Keyboard controller"},
    {0x09, 0x02, "Mouse controller"},
    {0x09, kAnySubclass, "Input device controller"},
    {0x0A, kAnySubclass, "Docking station"},
    {0x0B, kAnySubclass, "Processor"},
    {0x0C, 0x00, "FireWire controller"},
    {0x0C, 0x03, "USB controller"},
    {0x0C, 0x05, "SMBus controller"},
    {0x0C, kAnySubclass, "Serial bus controller"},
    {0x0D, kAnySubclass, "Wireless controller"},
    {0x0E, kAnySubclass, "Intelligent controller"},
    {0x0F, kAnySubclass, "Satellite communications controller"},
    {0x10, kAnySubclass, "Encryption controller"},
    {0x11, kAnySubclass, "Signal processing controller"},
    {0x12, kAnySubclass, "Processing accelerator"},
    {0x13, kAnySubclass, "Non-essential instrumentation"},
    {0x40, kAnySubclass, "Coprocessor"},
    {0xFF, kAnySubclass, "Unassigned class"},
};

// The most precise name of the class: its subclass's, else the class's, else
// "Unknown class".
[[nodiscard]] constexpr lib::StringView class_name(uint8_t class_code, uint8_t subclass) {
    lib::StringView whole;
    for (const ClassName& entry : kClassNames) {
        if (entry.m_class != class_code) {
            continue;
        }
        if (entry.m_subclass == subclass) {
            return entry.m_name;
        }
        if (entry.m_subclass == kAnySubclass) {
            whole = entry.m_name;
        }
    }
    return whole.empty() ? lib::StringView{"Unknown class"} : whole;
}

// The programming interface's name where it says something useful: the USB
// host controller type, AHCI, NVMe, HPET, I/O APIC. Empty otherwise.
[[nodiscard]] constexpr lib::StringView prog_if_name(uint8_t class_code, uint8_t subclass,
                                                    uint8_t prog_if) {
    if (class_code == kClassSerialBus && subclass == kSubclassUsb) {
        switch (prog_if) {
        case kProgIfUhci:
            return "UHCI";
        case kProgIfOhci:
            return "OHCI";
        case kProgIfEhci:
            return "EHCI";
        case kProgIfXhci:
            return "xHCI";
        case 0xFE:
            return "USB device";
        default:
            return "";
        }
    }
    if (class_code == kClassMassStorage && subclass == kSubclassSata && prog_if == kProgIfAhci) {
        return "AHCI";
    }
    if (class_code == kClassMassStorage && subclass == kSubclassNvm && prog_if == kProgIfNvme) {
        return "NVMe";
    }
    if (class_code == kClassSystem && subclass == 0x02 && prog_if == 0x03) {
        return "HPET";
    }
    if (class_code == kClassSystem && subclass == 0x00 && (prog_if == 0x10 || prog_if == 0x20)) {
        return "I/O APIC";
    }
    if (class_code == kClassDisplay && subclass == kSubclassVga && prog_if == 0x00) {
        return "VGA";
    }
    return "";
}

// ---- Vendors and devices ------------------------------------------------------------------

inline constexpr uint16_t kVendorIntel = 0x8086;
inline constexpr uint16_t kVendorAmd = 0x1022;
inline constexpr uint16_t kVendorQemu = 0x1234;    // the Bochs/QEMU VGA, the edu device
inline constexpr uint16_t kVendorRedHat = 0x1B36;  // QEMU's own devices
inline constexpr uint16_t kVendorVirtio = 0x1AF4;  // Red Hat, virtio

struct VendorName {
    uint16_t m_vendor;
    lib::StringView m_name;
};

inline constexpr VendorName kVendorNames[] = {
    {0x8086, "Intel"},
    {0x1022, "AMD"},
    {0x1002, "AMD/ATI"},
    {0x10DE, "NVIDIA"},
    {0x1234, "QEMU"},
    {0x1B36, "Red Hat"},
    {0x1AF4, "Red Hat (virtio)"},
    {0x15AD, "VMware"},
    {0x80EE, "VirtualBox"},
    {0x1414, "Microsoft"},
    {0x5853, "XenSource"},
    {0x1AE0, "Google"},
    {0x1D0F, "Amazon"},
    {0x10EC, "Realtek"},
    {0x14E4, "Broadcom"},
    {0x1000, "Broadcom/LSI"},
    {0x168C, "Qualcomm Atheros"},
    {0x1969, "Qualcomm Atheros"},
    {0x1B21, "ASMedia"},
    {0x1106, "VIA"},
    {0x1039, "SiS"},
    {0x104C, "Texas Instruments"},
    {0x1013, "Cirrus Logic"},
    {0x1274, "Ensoniq"},
    {0x1102, "Creative Labs"},
    {0x13F6, "C-Media"},
    {0x144D, "Samsung"},
    {0x15B7, "Western Digital"},
    {0x1C5C, "SK hynix"},
    {0x126F, "Silicon Motion"},
    {0x9005, "Adaptec"},
};

[[nodiscard]] constexpr lib::StringView vendor_name(uint16_t vendor) {
    for (const VendorName& entry : kVendorNames) {
        if (entry.m_vendor == vendor) {
            return entry.m_name;
        }
    }
    return "";
}

struct DeviceName {
    uint16_t m_vendor;
    uint16_t m_device;
    lib::StringView m_name;
};

inline constexpr DeviceName kDeviceNames[] = {
    // QEMU's i440FX machine (`-M pc`).
    {0x8086, 0x1237, "440FX PCI and memory controller"},
    {0x8086, 0x7000, "PIIX3 ISA bridge"},
    {0x8086, 0x7010, "PIIX3 IDE controller"},
    {0x8086, 0x7020, "PIIX3 USB UHCI controller"},
    {0x8086, 0x7110, "PIIX4 ISA bridge"},
    {0x8086, 0x7111, "PIIX4 IDE controller"},
    {0x8086, 0x7112, "PIIX4 USB UHCI controller"},
    {0x8086, 0x7113, "PIIX4 ACPI power management"},
    // QEMU's Q35 machine (`-M q35`).
    {0x8086, 0x29C0, "Q35 DRAM controller (host bridge)"},
    {0x8086, 0x2918, "ICH9 LPC interface (ISA bridge, ACPI)"},
    {0x8086, 0x2922, "ICH9 SATA controller (AHCI)"},
    {0x8086, 0x2930, "ICH9 SMBus controller"},
    {0x8086, 0x2934, "ICH9 USB UHCI controller 1"},
    {0x8086, 0x2935, "ICH9 USB UHCI controller 2"},
    {0x8086, 0x2936, "ICH9 USB UHCI controller 3"},
    {0x8086, 0x293A, "ICH9 USB EHCI controller 1"},
    {0x8086, 0x293C, "ICH9 USB EHCI controller 2"},
    {0x8086, 0x244E, "82801 DMI-to-PCI bridge"},
    // Network.
    {0x8086, 0x100E, "82540EM Gigabit Ethernet (e1000)"},
    {0x8086, 0x100C, "82544GC Gigabit Ethernet"},
    {0x8086, 0x100F, "82545EM Gigabit Ethernet"},
    {0x8086, 0x10D3, "82574L Gigabit Ethernet (e1000e)"},
    {0x8086, 0x10C9, "82576 Gigabit Ethernet (igb)"},
    {0x10EC, 0x8139, "RTL-8139 Fast Ethernet"},
    {0x10EC, 0x8168, "RTL8111/8168 Gigabit Ethernet"},
    {0x10EC, 0x8029, "RTL-8029 (NE2000) Ethernet"},
    {0x1022, 0x2000, "79C970 PCnet32 LANCE Ethernet"},
    // Audio.
    {0x8086, 0x2668, "ICH6 HD Audio controller"},
    {0x8086, 0x293E, "ICH9 HD Audio controller"},
    {0x8086, 0x2415, "82801AA AC'97 audio controller"},
    {0x1274, 0x5000, "ES1370 AudioPCI"},
    // Other Intel functions QEMU offers.
    {0x8086, 0x25AB, "6300ESB watchdog timer"},
    // Display.
    {0x1234, 0x1111, "standard VGA (Bochs VBE)"},
    {0x1013, 0x00B8, "GD 5446 VGA"},
    {0x15AD, 0x0405, "SVGA II adapter"},
    {0x80EE, 0xBEEF, "VirtualBox graphics adapter"},
    {0x1B36, 0x0100, "QXL paravirtual graphics"},
    // QEMU's own devices.
    {0x1234, 0x11E8, "edu educational device"},
    {0x1B36, 0x0001, "QEMU PCI-to-PCI bridge"},
    {0x1B36, 0x0002, "QEMU PCI 16550A serial adapter"},
    {0x1B36, 0x0005, "QEMU PCI test device"},
    {0x1B36, 0x0008, "QEMU PCIe host bridge"},
    {0x1B36, 0x000C, "QEMU PCIe root port"},
    {0x1B36, 0x000D, "QEMU xHCI USB host controller"},
    {0x1B36, 0x0010, "QEMU NVM Express controller"},
    {0x1B36, 0x0011, "QEMU PVPanic device"},
    // virtio (legacy and modern IDs).
    {0x1AF4, 0x1000, "virtio network (legacy)"},
    {0x1AF4, 0x1001, "virtio block (legacy)"},
    {0x1AF4, 0x1002, "virtio memory balloon (legacy)"},
    {0x1AF4, 0x1003, "virtio console (legacy)"},
    {0x1AF4, 0x1004, "virtio SCSI (legacy)"},
    {0x1AF4, 0x1005, "virtio RNG (legacy)"},
    {0x1AF4, 0x1041, "virtio network"},
    {0x1AF4, 0x1042, "virtio block"},
    {0x1AF4, 0x1043, "virtio console"},
    {0x1AF4, 0x1044, "virtio RNG"},
    {0x1AF4, 0x1045, "virtio memory balloon"},
    {0x1AF4, 0x1048, "virtio SCSI"},
    {0x1AF4, 0x1050, "virtio GPU"},
    {0x1AF4, 0x1052, "virtio input"},
    // VMware and VirtualBox.
    {0x15AD, 0x0740, "VMware VMCI"},
    {0x15AD, 0x07B0, "VMXNET3 Ethernet"},
    {0x15AD, 0x07C0, "PVSCSI controller"},
    {0x15AD, 0x0790, "VMware PCI bridge"},
    {0x80EE, 0xCAFE, "VirtualBox guest service"},
};

[[nodiscard]] constexpr lib::StringView device_name(uint16_t vendor, uint16_t device) {
    for (const DeviceName& entry : kDeviceNames) {
        if (entry.m_vendor == vendor && entry.m_device == device) {
            return entry.m_name;
        }
    }
    return "";
}

// A capability's short name, as lspci prints it ("MSI", "MSI-X", "PCIe", ...).
[[nodiscard]] constexpr lib::StringView capability_name(uint8_t id) {
    switch (id) {
    case 0x01:
        return "PM";
    case 0x02:
        return "AGP";
    case 0x03:
        return "VPD";
    case 0x04:
        return "SlotID";
    case 0x05:
        return "MSI";
    case 0x06:
        return "HotSwap";
    case 0x07:
        return "PCI-X";
    case 0x08:
        return "HT";
    case 0x09:
        return "Vendor";
    case 0x0A:
        return "Debug";
    case 0x0C:
        return "HotPlug";
    case 0x0D:
        return "SSVID";
    case 0x10:
        return "PCIe";
    case 0x11:
        return "MSI-X";
    case 0x12:
        return "SATA";
    case 0x13:
        return "AF";
    case 0x14:
        return "EA";
    default:
        return "?";
    }
}

}  // namespace valk::pci
