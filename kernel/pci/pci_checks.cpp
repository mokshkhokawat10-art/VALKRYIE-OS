// Compile-time checks of the PCI configuration format and the name tables
// (ROADMAP 10.1-10.3), compiled with the kernel like the other *_checks.cpp.
// Nothing here runs; a wrong constant fails the build.

#include <stdint.h>

#include "pci/config.hpp"
#include "pci/ids.hpp"

namespace valk::pci {

namespace {

// Mechanism #1: bus 0, device 1, function 1, register 0x0A (QEMU's PIIX3 IDE
// class code) is CONFIG_ADDRESS 0x80000908; the byte comes from 0xCFE.
static_assert(mechanism1_address(Address{0, 1, 1}, 0x0A) == 0x8000'0908u);
static_assert(mechanism1_address(Address{0xFF, 31, 7}, 0xFC) == 0x80FF'FFFCu);
static_assert(mechanism1_address(Address{2, 0, 0}, 0x3D) == 0x8002'003Cu);

// ECAM: bus 1, device 2, function 3, register 0x100 lies 1 MiB + 64 KiB +
// 12 KiB + 256 bytes into a window that starts at bus 0.
static_assert(ecam_offset(Address{1, 2, 3}, 0, 0x100) == 0x0011'3100u);
static_assert(ecam_offset(Address{0x80, 0, 0}, 0x80, 0) == 0);

static_assert(Address{0, 31, 7}.valid() && !Address{0, 32, 0}.valid() &&
              !Address{0, 0, 8}.valid());

static_assert(access_ok(0x00, 4, kConfigSize) && access_ok(0xFC, 4, kConfigSize));
static_assert(!access_ok(0xFE, 4, kConfigSize) && !access_ok(0x02, 4, kConfigSize));
static_assert(!access_ok(0x100, 1, kConfigSize) && access_ok(0x100, 2, kExtendedConfigSize));
static_assert(!access_ok(0x00, 3, kConfigSize) && !access_ok(0xFFF, 2, kExtendedConfigSize));

// BARs: QEMU's standard VGA (16 MiB prefetchable framebuffer at 0xFD000000),
// the PIIX3 IDE bus-master block (16 ports), a 64-bit 16 KiB BAR above 4 GiB.
static_assert(bar_kind(0xFD00'0008u) == BarKind::kMemory32);
static_assert(bar_base(0xFD00'0008u, 0) == 0xFD00'0000u);
static_assert(bar_size(0xFF00'0008u, 0, BarKind::kMemory32) == 16u << 20);
static_assert(bar_kind(0x0000'C041u) == BarKind::kIo && bar_base(0xC041u, 0) == 0xC040u);
static_assert(bar_size(0xFFFF'FFF1u, 0, BarKind::kIo) == 16);
static_assert(bar_size(0x0000'FFF1u, 0, BarKind::kIo) == 16);  // upper bits read as 0
static_assert(bar_kind(0x0000'000Cu) == BarKind::kMemory64);
static_assert(bar_base(0x0000'000Cu, 0x0000'0008u) == 0x8'0000'0000u);
static_assert(bar_size(0xFFFF'C00Cu, 0xFFFF'FFFFu, BarKind::kMemory64) == 16u << 10);
static_assert(bar_size(0x0000'000Cu, 0xFFFF'FFF0u, BarKind::kMemory64) == uint64_t{16} << 32);
// Unimplemented BARs size to 0.
static_assert(bar_size(0, 0, BarKind::kMemory32) == 0 && bar_size(0x1, 0, BarKind::kIo) == 0);
static_assert(bar_size(0x4, 0, BarKind::kMemory64) == 0);

// MSI message control: a 64-bit capable function that asks for 4 vectors.
static_assert(msi_data_offset(kMsi64Bit) == 12 && msi_data_offset(0) == 8);
static_assert(msi_vectors_requested(0x0084) == 4 && msi_vectors_requested(0) == 1);
static_assert(msix_table_size(0x0002) == 3 && msix_table_size(0x07FF) == 2048);
static_assert(pcie_port_type(0x0042) == 4);  // a root port
static_assert(pin_letter(1) == 'A' && pin_letter(4) == 'D' && pin_letter(0) == '-');

// Names.
static_assert(class_name(0x01, 0x01) == "IDE controller");
static_assert(class_name(0x06, 0x04) == "PCI-to-PCI bridge");
static_assert(class_name(0x01, 0x42) == "Mass storage controller");  // the class as a whole
static_assert(class_name(0x77, 0x00) == "Unknown class");
static_assert(prog_if_name(0x0C, 0x03, 0x30) == "xHCI");
static_assert(prog_if_name(0x01, 0x06, 0x01) == "AHCI");
static_assert(prog_if_name(0x02, 0x00, 0x00).empty());
static_assert(vendor_name(0x8086) == "Intel" && vendor_name(0x1234) == "QEMU");
static_assert(vendor_name(0x0001).empty());
static_assert(device_name(0x8086, 0x7010) == "PIIX3 IDE controller");
static_assert(device_name(0x1234, 0x11E8) == "edu educational device");
static_assert(class_name(0x00, 0xFF) == "Unclassified device");  // the edu device
static_assert(device_name(0x8086, 0xFFFF).empty());
static_assert(capability_name(0x05) == "MSI" && capability_name(0x11) == "MSI-X");

// No vendor appears twice, nor a device.
consteval bool vendors_unique() {
    for (size_t i = 0; i < sizeof(kVendorNames) / sizeof(kVendorNames[0]); ++i) {
        for (size_t j = i + 1; j < sizeof(kVendorNames) / sizeof(kVendorNames[0]); ++j) {
            if (kVendorNames[i].m_vendor == kVendorNames[j].m_vendor) {
                return false;
            }
        }
    }
    return true;
}
static_assert(vendors_unique(), "a vendor is listed twice");

consteval bool devices_unique() {
    constexpr size_t kCount = sizeof(kDeviceNames) / sizeof(kDeviceNames[0]);
    for (size_t i = 0; i < kCount; ++i) {
        for (size_t j = i + 1; j < kCount; ++j) {
            if (kDeviceNames[i].m_vendor == kDeviceNames[j].m_vendor &&
                kDeviceNames[i].m_device == kDeviceNames[j].m_device) {
                return false;
            }
        }
    }
    return true;
}
static_assert(devices_unique(), "a device is listed twice");

}  // namespace

}  // namespace valk::pci
