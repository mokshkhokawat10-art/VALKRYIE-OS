#pragma once

// ACPI tables (ROADMAP 10.5, ARCHITECTURE.md §7): constexpr parsers over the
// bytes of the firmware's tables, with no hardware access. Every read goes
// through a bounds-carrying span and is checked against the table's length
// first, so a malformed table gives an error status, never a read outside it.
// kernel/acpi/acpi_checks.cpp runs them on sample tables at compile time.
//
// Source: ACPI Specification 6.5, chapter 5.2 (RSDP 5.2.5, the system
// description header 5.2.6, RSDT 5.2.7, XSDT 5.2.8, FADT 5.2.9, MADT 5.2.12,
// the generic address structure 5.2.3.2); the PCI Firmware Specification 3.2,
// 4.1.2 (MCFG); the IA-PC HPET Specification 1.0a, 3.2.4 (HPET).

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::acpi {

using Bytes = lib::Span<const uint8_t>;

enum class Status : uint8_t {
    kOk,
    kTooShort,      // fewer bytes than the structure needs
    kBadSignature,
    kBadChecksum,
    kBadLength,     // a length field outside the bytes, or smaller than a header
    kNotFound,      // no RSDP, or no such table
    kNotMapped,     // outside the direct map
};

[[nodiscard]] constexpr lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kTooShort:
        return "too short";
    case Status::kBadSignature:
        return "bad signature";
    case Status::kBadChecksum:
        return "bad checksum";
    case Status::kBadLength:
        return "bad length";
    case Status::kNotFound:
        return "not found";
    case Status::kNotMapped:
        return "outside the direct map";
    }
    return "unknown status";
}

namespace detail {

// Little-endian loads. Precondition: the bytes are inside `b`.
[[nodiscard]] constexpr uint16_t u16(Bytes b, size_t at) {
    return static_cast<uint16_t>(b[at] | b[at + 1] << 8);
}

[[nodiscard]] constexpr uint32_t u32(Bytes b, size_t at) {
    return static_cast<uint32_t>(b[at]) | static_cast<uint32_t>(b[at + 1]) << 8 |
           static_cast<uint32_t>(b[at + 2]) << 16 | static_cast<uint32_t>(b[at + 3]) << 24;
}

[[nodiscard]] constexpr uint64_t u64(Bytes b, size_t at) {
    return uint64_t{u32(b, at)} | uint64_t{u32(b, at + 4)} << 32;
}

// `size` characters at `at` into `out` with a NUL; `out` has size + 1 bytes.
template <size_t N>
constexpr void copy_chars(Bytes b, size_t at, char (&out)[N]) {
    for (size_t i = 0; i + 1 < N; ++i) {
        out[i] = static_cast<char>(b[at + i]);
    }
    out[N - 1] = '\0';
}

}  // namespace detail

// Whether the bytes sum to 0 modulo 256, as every ACPI structure's do.
[[nodiscard]] constexpr bool checksum_ok(Bytes bytes) {
    uint8_t sum = 0;
    for (const uint8_t byte : bytes) {
        sum = static_cast<uint8_t>(sum + byte);
    }
    return sum == 0;
}

// Whether the 4 or 8 bytes at the start of `bytes` spell `signature`.
[[nodiscard]] constexpr bool signature_is(Bytes bytes, lib::StringView signature) {
    if (bytes.size() < signature.size()) {
        return false;
    }
    for (size_t i = 0; i < signature.size(); ++i) {
        if (bytes[i] != static_cast<uint8_t>(signature[i])) {
            return false;
        }
    }
    return true;
}

// ---- RSDP --------------------------------------------------------------------------------

inline constexpr lib::StringView kRsdpSignature = "RSD PTR ";
inline constexpr size_t kRsdpV1Size = 20;  // ACPI 1.0: revision 0
inline constexpr size_t kRsdpV2Size = 36;  // ACPI 2.0 and later: revision 2

struct Rsdp {
    char m_oem_id[7] = {};
    uint8_t m_revision = 0;
    uint32_t m_rsdt = 0;
    uint64_t m_xsdt = 0;  // revision 2 and later only
    uint32_t m_length = kRsdpV1Size;
};

[[nodiscard]] constexpr Status parse_rsdp(Bytes b, Rsdp& out) {
    if (b.size() < kRsdpV1Size) {
        return Status::kTooShort;
    }
    if (!signature_is(b, kRsdpSignature)) {
        return Status::kBadSignature;
    }
    if (!checksum_ok(b.subspan(0, kRsdpV1Size))) {
        return Status::kBadChecksum;
    }
    out = Rsdp{};
    detail::copy_chars(b, 9, out.m_oem_id);
    out.m_revision = b[15];
    out.m_rsdt = detail::u32(b, 16);
    if (out.m_revision >= 2) {
        if (b.size() < kRsdpV2Size) {
            return Status::kTooShort;
        }
        const uint32_t length = detail::u32(b, 20);
        if (length < kRsdpV2Size || length > b.size()) {
            return Status::kBadLength;
        }
        if (!checksum_ok(b.subspan(0, length))) {
            return Status::kBadChecksum;
        }
        out.m_length = length;
        out.m_xsdt = detail::u64(b, 24);
    }
    return Status::kOk;
}

// ---- The system description header --------------------------------------------------------

inline constexpr size_t kHeaderSize = 36;

struct Header {
    char m_signature[5] = {};
    uint32_t m_length = 0;
    uint8_t m_revision = 0;
    char m_oem_id[7] = {};
    char m_oem_table_id[9] = {};
    uint32_t m_oem_revision = 0;
    char m_creator_id[5] = {};
    uint32_t m_creator_revision = 0;
};

// The header in the first kHeaderSize bytes. kBadLength if its length is below
// the header's own size; whether the bytes reach that length is the caller's
// to check (it maps them after reading the header).
[[nodiscard]] constexpr Status parse_header(Bytes b, Header& out) {
    if (b.size() < kHeaderSize) {
        return Status::kTooShort;
    }
    out = Header{};
    detail::copy_chars(b, 0, out.m_signature);
    out.m_length = detail::u32(b, 4);
    out.m_revision = b[8];
    detail::copy_chars(b, 10, out.m_oem_id);
    detail::copy_chars(b, 16, out.m_oem_table_id);
    out.m_oem_revision = detail::u32(b, 24);
    detail::copy_chars(b, 28, out.m_creator_id);
    out.m_creator_revision = detail::u32(b, 32);
    for (size_t i = 0; i < 4; ++i) {
        const char c = out.m_signature[i];
        if (c < ' ' || c > '~') {
            return Status::kBadSignature;
        }
    }
    return out.m_length < kHeaderSize ? Status::kBadLength : Status::kOk;
}

// ---- RSDT and XSDT --------------------------------------------------------------------------

// Entries after the header: 32-bit addresses in the RSDT, 64-bit in the XSDT.
// Shifts, not division (CLAUDE.md).
[[nodiscard]] constexpr size_t root_entry_count(Bytes table, bool xsdt) {
    return table.size() < kHeaderSize ? 0 : (table.size() - kHeaderSize) >> (xsdt ? 3 : 2);
}

// Precondition: index < root_entry_count(table, xsdt).
[[nodiscard]] constexpr uint64_t root_entry(Bytes table, size_t index, bool xsdt) {
    return xsdt ? detail::u64(table, kHeaderSize + (index << 3))
                : detail::u32(table, kHeaderSize + (index << 2));
}

// ---- The generic address structure -----------------------------------------------------------

enum class AddressSpace : uint8_t {
    kMemory = 0,
    kIo = 1,
    kPciConfig = 2,
    kEmbeddedController = 3,
    kSmbus = 4,
    kFunctionalFixed = 0x7F,
};

[[nodiscard]] constexpr lib::StringView address_space_name(uint8_t space) {
    switch (static_cast<AddressSpace>(space)) {
    case AddressSpace::kMemory:
        return "memory";
    case AddressSpace::kIo:
        return "I/O";
    case AddressSpace::kPciConfig:
        return "PCI configuration";
    case AddressSpace::kEmbeddedController:
        return "embedded controller";
    case AddressSpace::kSmbus:
        return "SMBus";
    case AddressSpace::kFunctionalFixed:
        return "functional fixed hardware";
    }
    return "reserved";
}

struct GenericAddress {
    uint8_t m_space = 0;  // AddressSpace
    uint8_t m_bit_width = 0;
    uint8_t m_bit_offset = 0;
    uint8_t m_access_size = 0;
    uint64_t m_address = 0;  // 0: not present

    [[nodiscard]] constexpr bool present() const { return m_address != 0; }
    [[nodiscard]] constexpr bool is_io() const {
        return m_space == static_cast<uint8_t>(AddressSpace::kIo);
    }
};

inline constexpr size_t kGenericAddressSize = 12;

[[nodiscard]] constexpr GenericAddress read_generic_address(Bytes b, size_t at) {
    return GenericAddress{b[at], b[at + 1], b[at + 2], b[at + 3], detail::u64(b, at + 4)};
}

// ---- FADT ("FACP") ---------------------------------------------------------------------------

inline constexpr size_t kFadtV1Size = 116;     // ACPI 1.0
inline constexpr size_t kFadtResetSize = 129;  // with RESET_REG and RESET_VALUE
inline constexpr size_t kFadtV2Size = 244;     // ACPI 2.0: the X_ blocks

// FADT flags (5.2.9.3) the kernel uses.
inline constexpr uint32_t kFadtPowerButtonIsMethod = 1u << 4;  // PWR_BUTTON: no fixed button
inline constexpr uint32_t kFadtSleepButtonIsMethod = 1u << 5;
inline constexpr uint32_t kFadtTimerIs32Bit = 1u << 8;          // TMR_VAL_EXT
inline constexpr uint32_t kFadtResetRegisterSupported = 1u << 10;
inline constexpr uint32_t kFadtHardwareReduced = 1u << 20;

// IA-PC boot architecture flags (5.2.9.3, table 5.11).
inline constexpr uint16_t kBootLegacyDevices = 1u << 0;
inline constexpr uint16_t kBoot8042 = 1u << 1;
inline constexpr uint16_t kBootNoVga = 1u << 2;
inline constexpr uint16_t kBootNoMsi = 1u << 3;
inline constexpr uint16_t kBootNoCmosRtc = 1u << 5;

struct Fadt {
    uint32_t m_length = 0;
    uint8_t m_revision = 0;
    uint8_t m_minor_version = 0;
    uint64_t m_firmware_control = 0;  // the FACS
    uint64_t m_dsdt = 0;
    uint8_t m_pm_profile = 0;
    uint16_t m_sci_interrupt = 0;
    uint32_t m_smi_command = 0;  // 0: no SMI port, ACPI mode is always on
    uint8_t m_acpi_enable = 0;
    uint8_t m_acpi_disable = 0;
    // The fixed hardware register blocks: from the X_ fields where they are
    // set (2.0 and later), else from the 32-bit I/O port fields.
    GenericAddress m_pm1a_event;
    GenericAddress m_pm1b_event;
    GenericAddress m_pm1a_control;
    GenericAddress m_pm1b_control;
    GenericAddress m_pm2_control;
    GenericAddress m_pm_timer;
    GenericAddress m_gpe0;
    GenericAddress m_gpe1;
    uint8_t m_pm1_event_length = 0;
    uint8_t m_pm1_control_length = 0;
    uint8_t m_pm_timer_length = 0;
    uint8_t m_gpe0_length = 0;
    uint8_t m_gpe1_length = 0;
    uint8_t m_century = 0;  // the CMOS register of the century, 0 if none
    uint16_t m_boot_architecture = 0;
    uint32_t m_flags = 0;
    bool m_has_reset_register = false;
    GenericAddress m_reset_register;
    uint8_t m_reset_value = 0;
};

namespace detail {

// A 32-bit I/O port block as a generic address; nothing if the port is 0.
[[nodiscard]] constexpr GenericAddress io_block(uint32_t port, uint8_t length) {
    if (port == 0) {
        return GenericAddress{};
    }
    return GenericAddress{static_cast<uint8_t>(AddressSpace::kIo),
                          static_cast<uint8_t>(length * 8), 0, 0, port};
}

// The X_ field at `at` replaces `legacy` if the table has it and it is set.
[[nodiscard]] constexpr GenericAddress extended_block(Bytes b, size_t at, GenericAddress legacy) {
    if (b.size() < at + kGenericAddressSize) {
        return legacy;
    }
    const GenericAddress extended = read_generic_address(b, at);
    return extended.present() ? extended : legacy;
}

}  // namespace detail

// `table` holds the whole FADT, its length as the header says.
[[nodiscard]] constexpr Status parse_fadt(Bytes b, Fadt& out) {
    if (b.size() < kFadtV1Size) {
        return Status::kTooShort;
    }
    using detail::u16;
    using detail::u32;
    out = Fadt{};
    out.m_length = static_cast<uint32_t>(b.size());
    out.m_revision = b[8];
    out.m_firmware_control = u32(b, 36);
    out.m_dsdt = u32(b, 40);
    out.m_pm_profile = b[45];
    out.m_sci_interrupt = u16(b, 46);
    out.m_smi_command = u32(b, 48);
    out.m_acpi_enable = b[52];
    out.m_acpi_disable = b[53];
    out.m_pm1_event_length = b[88];
    out.m_pm1_control_length = b[89];
    out.m_pm_timer_length = b[91];
    out.m_gpe0_length = b[92];
    out.m_gpe1_length = b[93];
    out.m_century = b[108];
    out.m_boot_architecture = u16(b, 109);
    out.m_flags = u32(b, 112);
    out.m_pm1a_event = detail::io_block(u32(b, 56), out.m_pm1_event_length);
    out.m_pm1b_event = detail::io_block(u32(b, 60), out.m_pm1_event_length);
    out.m_pm1a_control = detail::io_block(u32(b, 64), out.m_pm1_control_length);
    out.m_pm1b_control = detail::io_block(u32(b, 68), out.m_pm1_control_length);
    out.m_pm2_control = detail::io_block(u32(b, 72), b[90]);
    out.m_pm_timer = detail::io_block(u32(b, 76), out.m_pm_timer_length);
    out.m_gpe0 = detail::io_block(u32(b, 80), out.m_gpe0_length);
    out.m_gpe1 = detail::io_block(u32(b, 84), out.m_gpe1_length);
    if (b.size() >= kFadtResetSize) {
        out.m_reset_register = read_generic_address(b, 116);
        out.m_reset_value = b[128];
        out.m_has_reset_register =
            (out.m_flags & kFadtResetRegisterSupported) != 0 && out.m_reset_register.present();
    }
    if (b.size() >= 132) {
        out.m_minor_version = static_cast<uint8_t>(b[131] & 0x0F);
    }
    if (b.size() >= 148) {
        const uint64_t x_firmware = detail::u64(b, 132);
        const uint64_t x_dsdt = detail::u64(b, 140);
        out.m_firmware_control = x_firmware != 0 ? x_firmware : out.m_firmware_control;
        out.m_dsdt = x_dsdt != 0 ? x_dsdt : out.m_dsdt;
    }
    out.m_pm1a_event = detail::extended_block(b, 148, out.m_pm1a_event);
    out.m_pm1b_event = detail::extended_block(b, 160, out.m_pm1b_event);
    out.m_pm1a_control = detail::extended_block(b, 172, out.m_pm1a_control);
    out.m_pm1b_control = detail::extended_block(b, 184, out.m_pm1b_control);
    out.m_pm2_control = detail::extended_block(b, 196, out.m_pm2_control);
    out.m_pm_timer = detail::extended_block(b, 208, out.m_pm_timer);
    out.m_gpe0 = detail::extended_block(b, 220, out.m_gpe0);
    out.m_gpe1 = detail::extended_block(b, 232, out.m_gpe1);
    return Status::kOk;
}

[[nodiscard]] constexpr lib::StringView pm_profile_name(uint8_t profile) {
    constexpr lib::StringView kNames[] = {
        "unspecified", "desktop",     "mobile",      "workstation", "enterprise server",
        "SOHO server", "appliance PC", "performance server", "tablet",
    };
    return profile < sizeof(kNames) / sizeof(kNames[0]) ? kNames[profile]
                                                        : lib::StringView{"reserved"};
}

// ---- MADT ("APIC") ---------------------------------------------------------------------------

inline constexpr size_t kMadtEntriesOffset = 44;
inline constexpr uint32_t kMadtPcAtCompatible = 1u << 0;  // the 8259s are there too

inline constexpr size_t kMaxCpus = 16;
inline constexpr size_t kMaxIoApics = 4;
inline constexpr size_t kMaxOverrides = 16;
inline constexpr size_t kMaxLocalNmis = 8;

enum class MadtType : uint8_t {
    kLocalApic = 0,
    kIoApic = 1,
    kInterruptOverride = 2,
    kNmiSource = 3,
    kLocalApicNmi = 4,
    kLocalApicAddress = 5,
    kLocalX2Apic = 9,
    kLocalX2ApicNmi = 10,
};

struct MadtCpu {
    uint32_t m_uid = 0;
    uint32_t m_apic_id = 0;
    bool m_enabled = false;
    bool m_online_capable = false;  // disabled now, but may be brought up
    bool m_x2apic = false;          // from a local x2APIC entry
};

struct MadtIoApic {
    uint8_t m_id = 0;
    uint32_t m_address = 0;
    uint32_t m_gsi_base = 0;  // its first global system interrupt
};

// An ISA IRQ that reaches an I/O APIC input other than its own number, or with
// other polarity or trigger mode than ISA's (active high, edge).
struct MadtOverride {
    uint8_t m_bus = 0;     // 0: ISA
    uint8_t m_source = 0;  // the IRQ
    uint32_t m_gsi = 0;
    uint16_t m_flags = 0;  // MPS INTI flags: polarity bits 0-1, trigger mode bits 2-3
};

struct MadtNmi {
    uint32_t m_uid = 0;  // 0xFF (0xFFFFFFFF for x2APIC): every processor
    uint16_t m_flags = 0;
    uint8_t m_lint = 0;  // LINT0 or LINT1
};

// MPS INTI flags: polarity and trigger mode, each 0 = as the bus defines.
[[nodiscard]] constexpr lib::StringView inti_polarity_name(uint16_t flags) {
    switch (flags & 0x3) {
    case 1:
        return "active high";
    case 3:
        return "active low";
    default:
        return "bus default";
    }
}

[[nodiscard]] constexpr lib::StringView inti_trigger_name(uint16_t flags) {
    switch ((flags >> 2) & 0x3) {
    case 1:
        return "edge";
    case 3:
        return "level";
    default:
        return "bus default";
    }
}

struct Madt {
    uint32_t m_local_apic_address = 0;
    uint32_t m_flags = 0;
    uint64_t m_local_apic_override = 0;  // a 64-bit address from entry type 5, 0 if none
    MadtCpu m_cpus[kMaxCpus];
    uint8_t m_cpu_count = 0;
    uint16_t m_cpu_entries = 0;  // every processor entry, kept or not
    MadtIoApic m_io_apics[kMaxIoApics];
    uint8_t m_io_apic_count = 0;
    MadtOverride m_overrides[kMaxOverrides];
    uint8_t m_override_count = 0;
    MadtNmi m_local_nmis[kMaxLocalNmis];
    uint8_t m_local_nmi_count = 0;
    uint8_t m_nmi_sources = 0;
    uint16_t m_other_entries = 0;  // types the kernel does not read
    bool m_truncated = false;      // more of a kind than the arrays hold

    [[nodiscard]] constexpr size_t enabled_cpus() const {
        size_t n = 0;
        for (uint8_t i = 0; i < m_cpu_count; ++i) {
            n += m_cpus[i].m_enabled ? 1 : 0;
        }
        return n;
    }

    // Field by field: a Madt is too large to build as a temporary on the
    // stack (CLAUDE.md). The arrays need no clearing: only the first
    // m_..._count entries mean anything.
    constexpr void clear() {
        m_local_apic_address = 0;
        m_flags = 0;
        m_local_apic_override = 0;
        m_cpu_count = 0;
        m_cpu_entries = 0;
        m_io_apic_count = 0;
        m_override_count = 0;
        m_local_nmi_count = 0;
        m_nmi_sources = 0;
        m_other_entries = 0;
        m_truncated = false;
    }
};

namespace detail {

template <typename T, size_t N>
constexpr bool keep(T (&array)[N], uint8_t& count, const T& value, bool& truncated) {
    if (count >= N) {
        truncated = true;
        return false;
    }
    array[count++] = value;
    return true;
}

}  // namespace detail

[[nodiscard]] constexpr Status parse_madt(Bytes b, Madt& out) {
    if (b.size() < kMadtEntriesOffset) {
        return Status::kTooShort;
    }
    using detail::u16;
    using detail::u32;
    out.clear();
    out.m_local_apic_address = u32(b, 36);
    out.m_flags = u32(b, 40);
    size_t at = kMadtEntriesOffset;
    while (b.size() - at >= 2) {
        const uint8_t type = b[at];
        const uint8_t length = b[at + 1];
        if (length < 2 || length > b.size() - at) {
            return Status::kBadLength;
        }
        const Bytes e = b.subspan(at, length);
        switch (static_cast<MadtType>(type)) {
        case MadtType::kLocalApic:
            if (length < 8) {
                return Status::kBadLength;
            }
            ++out.m_cpu_entries;
            detail::keep(out.m_cpus, out.m_cpu_count,
                         MadtCpu{e[2], e[3], (u32(e, 4) & 1) != 0, (u32(e, 4) & 2) != 0, false},
                         out.m_truncated);
            break;
        case MadtType::kLocalX2Apic:
            if (length < 16) {
                return Status::kBadLength;
            }
            ++out.m_cpu_entries;
            detail::keep(out.m_cpus, out.m_cpu_count,
                         MadtCpu{u32(e, 12), u32(e, 4), (u32(e, 8) & 1) != 0,
                                 (u32(e, 8) & 2) != 0, true},
                         out.m_truncated);
            break;
        case MadtType::kIoApic:
            if (length < 12) {
                return Status::kBadLength;
            }
            detail::keep(out.m_io_apics, out.m_io_apic_count,
                         MadtIoApic{e[2], u32(e, 4), u32(e, 8)}, out.m_truncated);
            break;
        case MadtType::kInterruptOverride:
            if (length < 10) {
                return Status::kBadLength;
            }
            detail::keep(out.m_overrides, out.m_override_count,
                         MadtOverride{e[2], e[3], u32(e, 4), u16(e, 8)}, out.m_truncated);
            break;
        case MadtType::kNmiSource:
            if (length < 8) {
                return Status::kBadLength;
            }
            ++out.m_nmi_sources;
            break;
        case MadtType::kLocalApicNmi:
            if (length < 6) {
                return Status::kBadLength;
            }
            detail::keep(out.m_local_nmis, out.m_local_nmi_count, MadtNmi{e[2], u16(e, 3), e[5]},
                         out.m_truncated);
            break;
        case MadtType::kLocalX2ApicNmi:
            if (length < 12) {
                return Status::kBadLength;
            }
            detail::keep(out.m_local_nmis, out.m_local_nmi_count,
                         MadtNmi{u32(e, 4), u16(e, 2), e[8]}, out.m_truncated);
            break;
        case MadtType::kLocalApicAddress:
            if (length < 12) {
                return Status::kBadLength;
            }
            out.m_local_apic_override = detail::u64(e, 4);
            break;
        default:
            ++out.m_other_entries;
            break;
        }
        at += length;
    }
    return Status::kOk;
}

// The ISA IRQ's global system interrupt: its override, else its own number.
[[nodiscard]] constexpr uint32_t isa_irq_to_gsi(const Madt& madt, uint8_t irq) {
    for (uint8_t i = 0; i < madt.m_override_count; ++i) {
        if (madt.m_overrides[i].m_bus == 0 && madt.m_overrides[i].m_source == irq) {
            return madt.m_overrides[i].m_gsi;
        }
    }
    return irq;
}

// ---- MCFG ------------------------------------------------------------------------------------

inline constexpr size_t kMcfgEntriesOffset = 44;
inline constexpr size_t kMcfgEntrySize = 16;
inline constexpr size_t kMaxMcfgEntries = 4;

struct McfgEntry {
    uint64_t m_base = 0;
    uint16_t m_segment = 0;
    uint8_t m_start_bus = 0;
    uint8_t m_end_bus = 0;
};

struct Mcfg {
    McfgEntry m_entries[kMaxMcfgEntries];
    uint8_t m_count = 0;
    bool m_truncated = false;
};

[[nodiscard]] constexpr Status parse_mcfg(Bytes b, Mcfg& out) {
    if (b.size() < kMcfgEntriesOffset) {
        return Status::kTooShort;
    }
    out = Mcfg{};
    for (size_t at = kMcfgEntriesOffset; b.size() - at >= kMcfgEntrySize; at += kMcfgEntrySize) {
        detail::keep(out.m_entries, out.m_count,
                     McfgEntry{detail::u64(b, at), detail::u16(b, at + 8), b[at + 10], b[at + 11]},
                     out.m_truncated);
    }
    return Status::kOk;
}

// ---- HPET ------------------------------------------------------------------------------------

inline constexpr size_t kHpetTableSize = 56;

struct HpetTable {
    uint32_t m_block_id = 0;  // the event timer block's ID register, as the firmware saw it
    GenericAddress m_address;
    uint8_t m_number = 0;
    uint16_t m_minimum_tick = 0;
};

[[nodiscard]] constexpr Status parse_hpet(Bytes b, HpetTable& out) {
    if (b.size() < kHpetTableSize) {
        return Status::kTooShort;
    }
    out = HpetTable{detail::u32(b, 36), read_generic_address(b, 40), b[52], detail::u16(b, 53)};
    return Status::kOk;
}

}  // namespace valk::acpi
