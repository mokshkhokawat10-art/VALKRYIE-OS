#pragma once

// ACPI in the kernel (ROADMAP 10.5, ARCHITECTURE.md §7): discovery of the
// firmware's tables and what the kernel reads from them.
//
//   acpi::init()   kmain, once, before the local APIC and PCI: the RSDP, the
//                  RSDT or XSDT, each table's header and checksum; the FADT,
//                  MADT, MCFG and HPET parsed; all of it logged
//   acpi::fadt(), madt(), mcfg(), hpet()    what the parsers found, or null
//   acpi::find_table("SSDT", n)             a table's bytes, through the direct map
//
// The RSDP comes from the boot loader (GRUB copies it into Multiboot2 tag 15 for
// ACPI 2.0 and later, tag 14 for 1.0; on UEFI that is the only way to it), else
// from the BIOS areas (the EBDA's first KiB, then 0xE0000-0xFFFFF). Tables stay
// where the firmware put them: their memory is not "available" in the memory
// map, so the frame allocator never hands it out, and the views stay valid.
// Only tables inside the direct map (below 4 GiB, ARCHITECTURE.md §4) are read.
// A table with a bad checksum is listed and not used.

#include <stddef.h>
#include <stdint.h>

#include "acpi/tables.hpp"
#include "lib/string_view.hpp"

namespace valk::acpi {

enum class RsdpSource : uint8_t {
    kNone,
    kBootLoaderNew,  // Multiboot2 tag 15
    kBootLoaderOld,  // Multiboot2 tag 14
    kBiosArea,       // found by scanning the EBDA and the BIOS ROM area
};

[[nodiscard]] lib::StringView rsdp_source_name(RsdpSource source);

inline constexpr size_t kMaxTables = 32;

struct TableInfo {
    char m_signature[5] = {};
    char m_oem_id[7] = {};
    char m_oem_table_id[9] = {};
    uint8_t m_revision = 0;
    uint32_t m_length = 0;
    uint64_t m_address = 0;
    bool m_checksum_ok = false;
};

struct Summary {
    bool m_present = false;     // an RSDP was found and its root table read
    RsdpSource m_source = RsdpSource::kNone;
    uint8_t m_revision = 0;     // the RSDP's: 0 for ACPI 1.0, 2 for 2.0 and later
    char m_oem_id[7] = {};
    bool m_xsdt = false;        // the root table is the XSDT (else the RSDT)
    uint64_t m_root_address = 0;
    size_t m_table_count = 0;   // in table_info(), the DSDT included
    size_t m_tables_skipped = 0;  // outside the direct map, malformed, or beyond kMaxTables
    bool m_has_fadt = false;
    bool m_has_madt = false;
    bool m_has_mcfg = false;
    bool m_has_hpet = false;
};

struct HpetInfo {
    bool m_present = false;   // the HPET table, and its registers answered
    uint64_t m_address = 0;
    uint8_t m_number = 0;
    uint16_t m_vendor = 0;
    uint8_t m_revision = 0;
    uint8_t m_timers = 0;
    bool m_counter_64bit = false;
    bool m_legacy_capable = false;
    uint32_t m_period_fs = 0;  // the counter's period, femtoseconds
};

// Finds and reads the tables (above). kOk if the root table was read; the
// reason otherwise, and the kernel runs without ACPI. Once, from kmain.
Status init();

[[nodiscard]] bool ready();
[[nodiscard]] Summary summary();

// The `index`th table, in the root table's order, then the DSDT. False past the last.
[[nodiscard]] bool table_info(size_t index, TableInfo& out);

// The bytes of the `instance`th table called `signature` with a good checksum,
// header included; empty if there is none.
[[nodiscard]] Bytes find_table(lib::StringView signature, size_t instance = 0);

// What the parsers found; null without the table (or with a bad one).
[[nodiscard]] const Fadt* fadt();
[[nodiscard]] const Madt* madt();
[[nodiscard]] const Mcfg* mcfg();
[[nodiscard]] HpetInfo hpet();

}  // namespace valk::acpi
