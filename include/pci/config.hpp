#pragma once

// The PCI configuration space (ROADMAP 10.1, ARCHITECTURE.md §7): addresses,
// registers and their fields, as constexpr code with no hardware access. The
// kernel's access mechanisms (kernel/pci/config.cpp) and the enumeration
// (kernel/pci/enumerate.cpp) are built on it; kernel/pci/pci_checks.cpp checks
// it at compile time.
//
// Sources: PCI Local Bus Specification 3.0 (chapter 6, the configuration space;
// 3.2.2.3.2, configuration mechanism #1), PCI Express Base Specification 3.0
// (7.2.2, the enhanced configuration access mechanism, ECAM), PCI Bus Power
// Management 1.2, and the MSI and MSI-X capability structures (PCI 3.0, 6.8).

#include <stddef.h>
#include <stdint.h>

namespace valk::pci {

// ---- Addresses ----------------------------------------------------------------------

inline constexpr uint16_t kBusCount = 256;
inline constexpr uint8_t kDevicesPerBus = 32;
inline constexpr uint8_t kFunctionsPerDevice = 8;

// Conventional configuration space: 256 bytes per function. PCI Express
// functions have 4096 through ECAM; mechanism #1 reaches only the first 256.
inline constexpr uint16_t kConfigSize = 256;
inline constexpr uint16_t kExtendedConfigSize = 4096;

// A function's position: bus 0-255, device 0-31, function 0-7. Segment 0 only.
struct Address {
    uint8_t m_bus = 0;
    uint8_t m_device = 0;
    uint8_t m_function = 0;

    [[nodiscard]] constexpr bool valid() const {
        return m_device < kDevicesPerBus && m_function < kFunctionsPerDevice;
    }
    friend constexpr bool operator==(const Address&, const Address&) = default;
};

// Configuration mechanism #1 (ports 0xCF8 and 0xCFC): the dword written to
// CONFIG_ADDRESS. Bit 31 enables the cycle; the register offset's low two bits
// are not part of it, the data port's byte lanes select them (0xCFC + offset & 3).
inline constexpr uint16_t kConfigAddressPort = 0xCF8;
inline constexpr uint16_t kConfigDataPort = 0xCFC;
inline constexpr uint32_t kConfigEnable = 1u << 31;

[[nodiscard]] constexpr uint32_t mechanism1_address(Address a, uint16_t offset) {
    return kConfigEnable | uint32_t{a.m_bus} << 16 | (a.m_device & 0x1Fu) << 11 |
           (a.m_function & 0x07u) << 8 | (offset & 0xFCu);
}

// ECAM: each function's 4 KiB at base + (bus - start_bus) << 20 | device << 15
// | function << 12, the register at its offset in that page.
[[nodiscard]] constexpr uint64_t ecam_offset(Address a, uint8_t start_bus, uint16_t offset) {
    return uint64_t{static_cast<uint8_t>(a.m_bus - start_bus)} << 20 |
           uint64_t{a.m_device & 0x1Fu} << 15 | uint64_t{a.m_function & 0x07u} << 12 |
           (offset & 0xFFFu);
}

// Whether `width` (1, 2 or 4) bytes at `offset` are an aligned access inside a
// configuration space of `space` bytes.
[[nodiscard]] constexpr bool access_ok(uint16_t offset, uint8_t width, uint16_t space) {
    return (width == 1 || width == 2 || width == 4) && (offset & (width - 1)) == 0 &&
           offset < space && width <= space - offset;
}

// ---- The common header (type 0 and type 1) ---------------------------------------------

inline constexpr uint16_t kVendorId = 0x00;
inline constexpr uint16_t kDeviceId = 0x02;
inline constexpr uint16_t kCommand = 0x04;
inline constexpr uint16_t kStatus = 0x06;
inline constexpr uint16_t kRevision = 0x08;
inline constexpr uint16_t kProgIf = 0x09;
inline constexpr uint16_t kSubclass = 0x0A;
inline constexpr uint16_t kClassCode = 0x0B;
inline constexpr uint16_t kCacheLineSize = 0x0C;
inline constexpr uint16_t kLatencyTimer = 0x0D;
inline constexpr uint16_t kHeaderType = 0x0E;
inline constexpr uint16_t kBist = 0x0F;
inline constexpr uint16_t kBar0 = 0x10;
inline constexpr uint16_t kCapabilitiesPointer = 0x34;
inline constexpr uint16_t kInterruptLine = 0x3C;
inline constexpr uint16_t kInterruptPin = 0x3D;

// Type 0 (an endpoint).
inline constexpr uint16_t kSubsystemVendorId = 0x2C;
inline constexpr uint16_t kSubsystemId = 0x2E;
inline constexpr uint8_t kEndpointBarCount = 6;

// Type 1 (a PCI-to-PCI bridge).
inline constexpr uint16_t kPrimaryBus = 0x18;
inline constexpr uint16_t kSecondaryBus = 0x19;
inline constexpr uint16_t kSubordinateBus = 0x1A;
inline constexpr uint8_t kBridgeBarCount = 2;

// No function answers: a read of the vendor register returns all ones.
inline constexpr uint16_t kNoVendor = 0xFFFF;

// The header type register: the layout in bits 0-6, multi-function in bit 7.
inline constexpr uint8_t kHeaderLayoutMask = 0x7F;
inline constexpr uint8_t kHeaderMultiFunction = 0x80;

enum class HeaderType : uint8_t {
    kEndpoint = 0x00,
    kPciBridge = 0x01,
    kCardBusBridge = 0x02,
};

// Command register bits.
inline constexpr uint16_t kCommandIoSpace = 1u << 0;
inline constexpr uint16_t kCommandMemorySpace = 1u << 1;
inline constexpr uint16_t kCommandBusMaster = 1u << 2;
inline constexpr uint16_t kCommandInterruptDisable = 1u << 10;

// Status register bits.
inline constexpr uint16_t kStatusInterrupt = 1u << 3;
inline constexpr uint16_t kStatusCapabilities = 1u << 4;

// Interrupt pin: 0 none, 1-4 INTA#-INTD#. Interrupt line: what the firmware
// routed it to on the 8259 PICs; 0xFF (or anything above 15) is unknown.
inline constexpr uint8_t kInterruptPinNone = 0;
inline constexpr uint8_t kInterruptLineUnknown = 0xFF;

[[nodiscard]] constexpr char pin_letter(uint8_t pin) {
    return pin >= 1 && pin <= 4 ? static_cast<char>('A' + pin - 1) : '-';
}

// ---- Base address registers ---------------------------------------------------------

enum class BarKind : uint8_t {
    kNone,      // unimplemented: reads as 0 and sizes to 0
    kIo,        // I/O space: bit 0 set, the address in bits 2-31
    kMemory32,  // memory below 4 GiB
    kMemory64,  // memory anywhere; the next BAR holds the upper half
};

inline constexpr uint32_t kBarIoSpace = 1u << 0;
inline constexpr uint32_t kBarMemoryTypeMask = 0x6;
inline constexpr uint32_t kBarMemoryType64 = 0x4;
inline constexpr uint32_t kBarPrefetchable = 1u << 3;
inline constexpr uint32_t kBarIoAddressMask = ~uint32_t{0x3};
inline constexpr uint32_t kBarMemoryAddressMask = ~uint32_t{0xF};

// A BAR's kind from its low dword. A zero register is unimplemented only if it
// also sizes to zero; the enumeration decides that.
[[nodiscard]] constexpr BarKind bar_kind(uint32_t low) {
    if ((low & kBarIoSpace) != 0) {
        return BarKind::kIo;
    }
    return (low & kBarMemoryTypeMask) == kBarMemoryType64 ? BarKind::kMemory64
                                                          : BarKind::kMemory32;
}

// The base address: `high` is the next BAR's value for a 64-bit memory BAR.
[[nodiscard]] constexpr uint64_t bar_base(uint32_t low, uint32_t high) {
    switch (bar_kind(low)) {
    case BarKind::kIo:
        return low & kBarIoAddressMask;
    case BarKind::kMemory64:
        return uint64_t{high} << 32 | (low & kBarMemoryAddressMask);
    case BarKind::kMemory32:
    case BarKind::kNone:
        break;
    }
    return low & kBarMemoryAddressMask;
}

// The size from what the BAR reads after all ones were written to it (both
// halves for a 64-bit BAR): the lowest address bit that stayed set. 0 if none
// did. I/O BARs implement only 16 address bits on x86, whatever the upper ones read.
[[nodiscard]] constexpr uint64_t bar_size(uint32_t low_mask, uint32_t high_mask, BarKind kind) {
    uint64_t mask = 0;
    switch (kind) {
    case BarKind::kIo: {
        const uint32_t bits = low_mask & kBarIoAddressMask & 0xFFFFu;
        if (bits == 0) {
            return 0;
        }
        mask = 0xFFFF'FFFF'FFFF'0000u | bits;
        break;
    }
    case BarKind::kMemory64:
        mask = uint64_t{high_mask} << 32 | (low_mask & kBarMemoryAddressMask);
        if (mask == 0) {
            return 0;
        }
        break;
    case BarKind::kMemory32: {
        const uint32_t bits = low_mask & kBarMemoryAddressMask;
        if (bits == 0) {
            return 0;
        }
        mask = 0xFFFF'FFFF'0000'0000u | bits;
        break;
    }
    case BarKind::kNone:
        return 0;
    }
    return ~mask + 1;  // the lowest set bit's value: two's complement of the mask
}

// ---- Capabilities ---------------------------------------------------------------------

// The capability list: from kCapabilitiesPointer, each entry an ID byte and a
// next-pointer byte, dword-aligned, in 0x40-0xFF. A loop or a pointer below
// 0x40 ends the walk (the enumeration bounds it to kMaxCapabilityWalk entries).
inline constexpr uint8_t kCapabilityFirstOffset = 0x40;
inline constexpr size_t kMaxCapabilityWalk = 48;

enum class CapabilityId : uint8_t {
    kPowerManagement = 0x01,
    kAgp = 0x02,
    kVpd = 0x03,
    kSlotId = 0x04,
    kMsi = 0x05,
    kHotSwap = 0x06,
    kPciX = 0x07,
    kHyperTransport = 0x08,
    kVendorSpecific = 0x09,
    kDebugPort = 0x0A,
    kResourceControl = 0x0B,
    kHotPlug = 0x0C,
    kBridgeSubsystemVendor = 0x0D,
    kAgp8x = 0x0E,
    kSecureDevice = 0x0F,
    kPciExpress = 0x10,
    kMsiX = 0x11,
    kSata = 0x12,
    kAdvancedFeatures = 0x13,
    kEnhancedAllocation = 0x14,
    kFlatteningPortalBridge = 0x15,
};

// MSI (capability 0x05): message control at +2; message address at +4 (low)
// and +8 (high, 64-bit capable only); data at +8 (32-bit) or +12 (64-bit).
inline constexpr uint16_t kMsiControl = 2;
inline constexpr uint16_t kMsiAddressLow = 4;
inline constexpr uint16_t kMsiAddressHigh = 8;
inline constexpr uint16_t kMsiEnable = 1u << 0;
inline constexpr uint16_t kMsiMultipleCapableMask = 0x7u << 1;   // log2 of vectors asked for
inline constexpr uint16_t kMsiMultipleEnableMask = 0x7u << 4;    // log2 of vectors granted
inline constexpr uint16_t kMsi64Bit = 1u << 7;
inline constexpr uint16_t kMsiPerVectorMasking = 1u << 8;

[[nodiscard]] constexpr uint16_t msi_data_offset(uint16_t control) {
    return (control & kMsi64Bit) != 0 ? 12 : 8;
}

// Vectors the function asks for: 1, 2, 4, 8, 16 or 32.
[[nodiscard]] constexpr uint8_t msi_vectors_requested(uint16_t control) {
    const uint16_t log2 = (control & kMsiMultipleCapableMask) >> 1;
    return log2 <= 5 ? static_cast<uint8_t>(1u << log2) : 32;
}

// MSI-X (capability 0x11): message control at +2 (table size - 1 in bits 0-10,
// function mask bit 14, enable bit 15); the table's BAR and offset at +4, the
// pending-bit array's at +8 (BAR in bits 0-2, offset in the rest).
inline constexpr uint16_t kMsiXControl = 2;
inline constexpr uint16_t kMsiXTable = 4;
inline constexpr uint16_t kMsiXPendingArray = 8;
inline constexpr uint16_t kMsiXTableSizeMask = 0x07FF;
inline constexpr uint16_t kMsiXFunctionMask = 1u << 14;
inline constexpr uint16_t kMsiXEnable = 1u << 15;
inline constexpr uint32_t kMsiXBirMask = 0x7;

[[nodiscard]] constexpr uint16_t msix_table_size(uint16_t control) {
    return static_cast<uint16_t>((control & kMsiXTableSizeMask) + 1);
}

// One MSI-X table entry: 16 bytes, address low and high, data, vector control
// (bit 0: masked).
inline constexpr size_t kMsiXEntrySize = 16;
inline constexpr size_t kMsiXEntryAddressLow = 0;
inline constexpr size_t kMsiXEntryAddressHigh = 4;
inline constexpr size_t kMsiXEntryData = 8;
inline constexpr size_t kMsiXEntryControl = 12;
inline constexpr uint32_t kMsiXEntryMasked = 1u << 0;

// PCI Express (capability 0x10): the capabilities register at +2 gives the
// device/port type in bits 4-7.
inline constexpr uint16_t kPcieCapabilities = 2;

[[nodiscard]] constexpr uint8_t pcie_port_type(uint16_t capabilities) {
    return static_cast<uint8_t>((capabilities >> 4) & 0xF);
}

// Power management (capability 0x01): PMCSR at +4, the power state D0-D3hot
// in bits 0-1.
inline constexpr uint16_t kPmControlStatus = 4;

[[nodiscard]] constexpr uint8_t pm_power_state(uint16_t pmcsr) {
    return static_cast<uint8_t>(pmcsr & 0x3);
}

}  // namespace valk::pci
