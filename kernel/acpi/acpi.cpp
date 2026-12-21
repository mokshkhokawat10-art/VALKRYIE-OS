// ACPI table discovery and parsing (ROADMAP 10.5, include/acpi/acpi.hpp).
// Every table is reached through the direct map and parsed by the constexpr
// parsers of include/acpi/tables.hpp; nothing here writes to firmware memory.

#include "acpi/acpi.hpp"

#include <stddef.h>
#include <stdint.h>

#include "acpi/tables.hpp"
#include "arch/x86/cpu.hpp"
#include "arch/x86/mmio.hpp"
#include "boot/boot_info.hpp"
#include "core/assert.hpp"
#include "core/log.hpp"
#include "interrupts/apic.hpp"
#include "lib/string_view.hpp"
#include "memory/address.hpp"
#include "memory/phys_map.hpp"

namespace valk::acpi {

namespace {

// A sanity bound: firmware tables are kilobytes, a DSDT some hundred at most.
constexpr uint32_t kMaxTableLength = 4u << 20;

// The BIOS data area's pointer to the EBDA (a real-mode segment), and the
// areas the RSDP may be in on a BIOS machine (ACPI 6.5, 5.2.5.1).
constexpr uint64_t kEbdaPointer = 0x40E;
constexpr size_t kEbdaSearchSize = 1024;
constexpr uint64_t kBiosAreaStart = 0xE0000;
constexpr size_t kBiosAreaSize = 0x20000;

// The HPET's general capabilities and ID register (HPET 1.0a, 2.3.4).
constexpr size_t kHpetRegisterSize = 0x400;
constexpr size_t kHpetCapabilities = 0x000;

struct Table {
    TableInfo m_info;
    Bytes m_bytes;  // the whole table; empty if its checksum is bad
};

constinit Table tables[kMaxTables] = {};
constinit size_t table_count = 0;
constinit Summary the_summary = {};
constinit bool initialized = false;
constinit bool have_fadt = false;
constinit bool have_madt = false;
constinit bool have_mcfg = false;
constinit Fadt the_fadt = {};
constinit Madt the_madt = {};
constinit Mcfg the_mcfg = {};
constinit HpetInfo the_hpet = {};

template <size_t N>
void copy_text(const char (&from)[N], char (&to)[N]) {
    for (size_t i = 0; i < N; ++i) {
        to[i] = from[i];
    }
}

[[nodiscard]] bool map_bytes(uint64_t phys, size_t length, Bytes& out) {
    mm::VirtAddr virt;
    if (!mm::phys_to_virt(mm::PhysAddr{phys}, length, virt)) {
        return false;
    }
    out = Bytes{virt.as_ptr<const uint8_t>(), length};
    return true;
}

// ---- The RSDP ------------------------------------------------------------------------------

[[nodiscard]] bool rsdp_from_boot_loader(Rsdp& out, RsdpSource& source) {
    const lib::Span<const char> copy = boot::info().acpi_rsdp();
    if (copy.empty()) {
        return false;
    }
    const Bytes bytes{reinterpret_cast<const uint8_t*>(copy.data()), copy.size()};
    if (const Status status = parse_rsdp(bytes, out); status != Status::kOk) {
        log::warn("acpi: the boot loader's copy of the RSDP: %s", status_name(status));
        return false;
    }
    source = boot::info().acpi_rsdp_is_new() ? RsdpSource::kBootLoaderNew
                                             : RsdpSource::kBootLoaderOld;
    return true;
}

// The first valid RSDP on a 16-byte boundary in [start, start + size).
[[nodiscard]] bool scan_for_rsdp(uint64_t start, size_t size, Rsdp& out, uint64_t& found) {
    Bytes area;
    if (!map_bytes(start, size, area)) {
        return false;
    }
    for (size_t at = 0; size - at >= kRsdpV1Size; at += 16) {
        const Bytes candidate = area.subspan(at, size - at);
        if (signature_is(candidate, kRsdpSignature) && parse_rsdp(candidate, out) == Status::kOk) {
            found = start + at;
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool rsdp_from_bios_areas(Rsdp& out, uint64_t& found) {
    Bytes pointer;
    if (map_bytes(kEbdaPointer, 2, pointer)) {
        const uint64_t ebda = uint64_t{detail::u16(pointer, 0)} << 4;
        // Only a plausible EBDA: in conventional memory, below the video area.
        if (ebda >= 0x80000 && ebda + kEbdaSearchSize <= 0xA0000 &&
            scan_for_rsdp(ebda, kEbdaSearchSize, out, found)) {
            return true;
        }
    }
    return scan_for_rsdp(kBiosAreaStart, kBiosAreaSize, out, found);
}

// ---- Tables --------------------------------------------------------------------------------

// Reads the table at `address` into the list and logs it. Its bytes when its
// checksum is good, empty otherwise.
Bytes add_table(uint64_t address, lib::StringView expected) {
    if (table_count == kMaxTables) {
        ++the_summary.m_tables_skipped;
        log::warn("acpi:   table at 0x%08X not read: at most %u tables", address, kMaxTables);
        return {};
    }
    Bytes head;
    if (address == 0 || !map_bytes(address, kHeaderSize, head)) {
        ++the_summary.m_tables_skipped;
        log::warn("acpi:   table at 0x%016X is outside the direct map; skipped", address);
        return {};
    }
    Header header;
    const Status parsed = parse_header(head, header);
    if (parsed != Status::kOk || header.m_length > kMaxTableLength) {
        ++the_summary.m_tables_skipped;
        log::warn("acpi:   table at 0x%08X: %s; skipped", address,
                  parsed != Status::kOk ? status_name(parsed) : lib::StringView{"too long"});
        return {};
    }
    Bytes whole;
    if (!map_bytes(address, header.m_length, whole)) {
        ++the_summary.m_tables_skipped;
        log::warn("acpi:   %s at 0x%08X runs past the direct map; skipped",
                  lib::StringView{header.m_signature}, address);
        return {};
    }
    Table& table = tables[table_count++];
    TableInfo& info = table.m_info;
    copy_text(header.m_signature, info.m_signature);
    copy_text(header.m_oem_id, info.m_oem_id);
    copy_text(header.m_oem_table_id, info.m_oem_table_id);
    info.m_revision = header.m_revision;
    info.m_length = header.m_length;
    info.m_address = address;
    info.m_checksum_ok = checksum_ok(whole);
    table.m_bytes = info.m_checksum_ok ? whole : Bytes{};

    const bool unexpected = !expected.empty() && !signature_is(whole, expected);
    log::info("acpi:   %s at 0x%08X, %u bytes, revision %u, OEM \"%s\" \"%s\"%s%s",
              lib::StringView{info.m_signature}, address, info.m_length, info.m_revision,
              lib::StringView{info.m_oem_id}, lib::StringView{info.m_oem_table_id},
              info.m_checksum_ok ? "" : ", bad checksum: not used",
              unexpected ? ", not the expected signature" : "");
    return unexpected ? Bytes{} : table.m_bytes;
}

void read_hpet(const HpetTable& table) {
    the_hpet = HpetInfo{};
    the_hpet.m_address = table.m_address.m_address;
    the_hpet.m_number = table.m_number;
    mm::VirtAddr virt;
    if (table.m_address.m_space != static_cast<uint8_t>(AddressSpace::kMemory) ||
        !mm::phys_to_virt(mm::PhysAddr{table.m_address.m_address}, kHpetRegisterSize, virt)) {
        log::warn("acpi: HPET registers not reachable (%s space at 0x%016X)",
                  address_space_name(table.m_address.m_space), table.m_address.m_address);
        return;
    }
    const arch::MmioWindow registers{virt.as_ptr<volatile uint8_t>(), kHpetRegisterSize};
    const uint64_t capabilities = registers.read64(kHpetCapabilities);
    const auto period = static_cast<uint32_t>(capabilities >> 32);
    if (capabilities == ~uint64_t{0} || period == 0) {
        log::warn("acpi: HPET at 0x%08X does not answer", the_hpet.m_address);
        return;
    }
    the_hpet.m_present = true;
    the_hpet.m_revision = static_cast<uint8_t>(capabilities);
    the_hpet.m_timers = static_cast<uint8_t>(((capabilities >> 8) & 0x1F) + 1);
    the_hpet.m_counter_64bit = ((capabilities >> 13) & 1) != 0;
    the_hpet.m_legacy_capable = ((capabilities >> 15) & 1) != 0;
    the_hpet.m_vendor = static_cast<uint16_t>(capabilities >> 16);
    the_hpet.m_period_fs = period;
}

// ---- Logging what was found ----------------------------------------------------------------

void log_io_block(lib::StringView name, const GenericAddress& block) {
    if (!block.present()) {
        return;
    }
    log::info("acpi:   %s: %s 0x%X, %u bits", name, address_space_name(block.m_space),
              block.m_address, block.m_bit_width);
}

void log_fadt() {
    const Fadt& f = the_fadt;
    log::info("acpi: FADT: SCI on IRQ %u, preferred profile %s, flags 0x%08X, boot "
              "architecture 0x%04X%s",
              f.m_sci_interrupt, pm_profile_name(f.m_pm_profile), f.m_flags,
              f.m_boot_architecture,
              (f.m_flags & kFadtHardwareReduced) != 0 ? ", hardware-reduced ACPI" : "");
    log_io_block("PM1a events", f.m_pm1a_event);
    log_io_block("PM1b events", f.m_pm1b_event);
    log_io_block("PM1a control", f.m_pm1a_control);
    log_io_block("PM1b control", f.m_pm1b_control);
    log_io_block("PM timer", f.m_pm_timer);
    log_io_block("GPE0", f.m_gpe0);
    log_io_block("GPE1", f.m_gpe1);
    if (f.m_smi_command != 0) {
        log::info("acpi:   SMI command port 0x%X: ACPI enable 0x%02X, disable 0x%02X",
                  f.m_smi_command, f.m_acpi_enable, f.m_acpi_disable);
    } else {
        log::info("acpi:   no SMI command port: the hardware is always in ACPI mode");
    }
    if (f.m_has_reset_register) {
        log::info("acpi:   reset register: %s 0x%X, value 0x%02X",
                  address_space_name(f.m_reset_register.m_space), f.m_reset_register.m_address,
                  f.m_reset_value);
    } else {
        log::info("acpi:   no reset register");
    }
}

void log_madt() {
    const Madt& m = the_madt;
    log::info("acpi: MADT: local APIC at 0x%08X%s; %u processors, %u enabled%s",
              m.m_local_apic_address,
              (m.m_flags & kMadtPcAtCompatible) != 0 ? ", 8259 PICs present" : "",
              m.m_cpu_entries, m.enabled_cpus(), m.m_truncated ? " (list truncated)" : "");
    if (m.m_local_apic_override != 0) {
        log::info("acpi:   local APIC address override 0x%016X", m.m_local_apic_override);
    }
    for (uint8_t i = 0; i < m.m_cpu_count; ++i) {
        const MadtCpu& cpu = m.m_cpus[i];
        log::info("acpi:   processor %u: %s ID %u, %s", cpu.m_uid,
                  cpu.m_x2apic ? "x2APIC" : "APIC", cpu.m_apic_id,
                  cpu.m_enabled          ? "enabled"
                  : cpu.m_online_capable ? "online-capable"
                                         : "disabled");
    }
    for (uint8_t i = 0; i < m.m_io_apic_count; ++i) {
        const MadtIoApic& io = m.m_io_apics[i];
        apic::IoApicInfo probe;
        if (apic::probe_io_apic(io.m_address, probe)) {
            log::info("acpi:   I/O APIC %u at 0x%08X: GSI %u-%u, version 0x%02X (described, "
                      "not used)",
                      io.m_id, io.m_address, io.m_gsi_base,
                      io.m_gsi_base + probe.m_redirection_entries - 1, probe.m_version);
        } else {
            log::warn("acpi:   I/O APIC %u at 0x%08X: GSI base %u, registers not reachable",
                      io.m_id, io.m_address, io.m_gsi_base);
        }
    }
    for (uint8_t i = 0; i < m.m_override_count; ++i) {
        const MadtOverride& o = m.m_overrides[i];
        log::info("acpi:   override: ISA IRQ %u -> GSI %u, %s, %s", o.m_source, o.m_gsi,
                  inti_polarity_name(o.m_flags), inti_trigger_name(o.m_flags));
    }
    for (uint8_t i = 0; i < m.m_local_nmi_count; ++i) {
        const MadtNmi& n = m.m_local_nmis[i];
        log::info("acpi:   NMI on LINT%u of %s", n.m_lint,
                  n.m_uid == 0xFF || n.m_uid == 0xFFFF'FFFFu ? lib::StringView{"every processor"}
                                                            : lib::StringView{"one processor"});
    }
}

void log_hpet() {
    if (!the_hpet.m_present) {
        return;
    }
    const uint64_t khz = 1'000'000'000'000ull / the_hpet.m_period_fs;
    log::info("acpi: HPET %u at 0x%08X: %u timers, %u-bit counter, %u.%03u MHz, vendor "
              "0x%04X%s",
              the_hpet.m_number, the_hpet.m_address, the_hpet.m_timers,
              the_hpet.m_counter_64bit ? 64u : 32u, khz / 1000, khz % 1000, the_hpet.m_vendor,
              the_hpet.m_legacy_capable ? ", legacy replacement capable" : "");
}

void log_mcfg() {
    for (uint8_t i = 0; i < the_mcfg.m_count; ++i) {
        const McfgEntry& e = the_mcfg.m_entries[i];
        log::info("acpi: MCFG: ECAM window at 0x%08X, segment %u, buses %02X-%02X", e.m_base,
                  e.m_segment, e.m_start_bus, e.m_end_bus);
    }
}

// Parses the tables the kernel uses, by signature.
void parse_known(Bytes table) {
    if (table.empty()) {
        return;
    }
    if (signature_is(table, "FACP") && !have_fadt) {
        have_fadt = parse_fadt(table, the_fadt) == Status::kOk;
    } else if (signature_is(table, "APIC") && !have_madt) {
        have_madt = parse_madt(table, the_madt) == Status::kOk;
    } else if (signature_is(table, "MCFG") && !have_mcfg) {
        have_mcfg = parse_mcfg(table, the_mcfg) == Status::kOk;
    } else if (signature_is(table, "HPET") && !the_summary.m_has_hpet) {
        HpetTable hpet_table;
        if (parse_hpet(table, hpet_table) == Status::kOk) {
            the_summary.m_has_hpet = true;
            read_hpet(hpet_table);
        }
    }
}

}  // namespace

lib::StringView rsdp_source_name(RsdpSource source) {
    switch (source) {
    case RsdpSource::kNone:
        return "none";
    case RsdpSource::kBootLoaderNew:
        return "the boot loader (Multiboot2 tag 15)";
    case RsdpSource::kBootLoaderOld:
        return "the boot loader (Multiboot2 tag 14)";
    case RsdpSource::kBiosArea:
        return "the BIOS area";
    }
    return "unknown";
}

Status init() {
    VALK_ASSERT(!initialized, "acpi: init() called twice");
    initialized = true;

    Rsdp rsdp;
    RsdpSource source = RsdpSource::kNone;
    uint64_t rsdp_address = 0;
    if (!rsdp_from_boot_loader(rsdp, source)) {
        if (!rsdp_from_bios_areas(rsdp, rsdp_address)) {
            log::info("acpi: no RSDP from the boot loader or in the BIOS areas: no ACPI");
            return Status::kNotFound;
        }
        source = RsdpSource::kBiosArea;
    }
    the_summary.m_source = source;
    the_summary.m_revision = rsdp.m_revision;
    copy_text(rsdp.m_oem_id, the_summary.m_oem_id);
    if (source == RsdpSource::kBiosArea) {
        log::info("acpi: RSDP at 0x%08X in %s, revision %u (ACPI %s), OEM \"%s\"", rsdp_address,
                  rsdp_source_name(source), rsdp.m_revision,
                  rsdp.m_revision >= 2 ? "2.0 or later" : "1.0", lib::StringView{rsdp.m_oem_id});
    } else {
        log::info("acpi: RSDP from %s, revision %u (ACPI %s), OEM \"%s\"",
                  rsdp_source_name(source), rsdp.m_revision,
                  rsdp.m_revision >= 2 ? "2.0 or later" : "1.0", lib::StringView{rsdp.m_oem_id});
    }

    // The XSDT where there is one, else the RSDT; the RSDT also if the XSDT is
    // unusable.
    Bytes root;
    bool xsdt = false;
    if (rsdp.m_revision >= 2 && rsdp.m_xsdt != 0) {
        log::info("acpi: XSDT at 0x%016X", rsdp.m_xsdt);
        root = add_table(rsdp.m_xsdt, "XSDT");
        xsdt = !root.empty();
    }
    if (root.empty() && rsdp.m_rsdt != 0) {
        log::info("acpi: RSDT at 0x%08X", rsdp.m_rsdt);
        root = add_table(rsdp.m_rsdt, "RSDT");
    }
    if (root.empty()) {
        log::warn("acpi: no usable root table: no ACPI");
        return Status::kBadChecksum;
    }
    the_summary.m_present = true;
    the_summary.m_xsdt = xsdt;
    the_summary.m_root_address = xsdt ? rsdp.m_xsdt : rsdp.m_rsdt;

    const size_t entries = root_entry_count(root, xsdt);
    for (size_t i = 0; i < entries; ++i) {
        parse_known(add_table(root_entry(root, i, xsdt), {}));
    }
    // The DSDT is named by the FADT, not by the root table.
    if (have_fadt && the_fadt.m_dsdt != 0) {
        static_cast<void>(add_table(the_fadt.m_dsdt, "DSDT"));
    }
    the_summary.m_table_count = table_count;
    the_summary.m_has_fadt = have_fadt;
    the_summary.m_has_madt = have_madt;
    the_summary.m_has_mcfg = have_mcfg;

    if (have_fadt) {
        log_fadt();
    }
    if (have_madt) {
        log_madt();
    }
    log_hpet();
    if (have_mcfg) {
        log_mcfg();
    }
    log::info("acpi: %u tables read%s", table_count,
              the_summary.m_tables_skipped != 0 ? ", some skipped (above)" : "");
    return Status::kOk;
}

bool ready() {
    return the_summary.m_present;
}

Summary summary() {
    return the_summary;
}

bool table_info(size_t index, TableInfo& out) {
    if (index >= table_count) {
        return false;
    }
    out = tables[index].m_info;
    return true;
}

Bytes find_table(lib::StringView signature, size_t instance) {
    for (size_t i = 0; i < table_count; ++i) {
        const Table& table = tables[i];
        if (table.m_bytes.empty() || lib::StringView{table.m_info.m_signature} != signature) {
            continue;
        }
        if (instance == 0) {
            return table.m_bytes;
        }
        --instance;
    }
    return {};
}

const Fadt* fadt() {
    return have_fadt ? &the_fadt : nullptr;
}

const Madt* madt() {
    return have_madt ? &the_madt : nullptr;
}

const Mcfg* mcfg() {
    return have_mcfg ? &the_mcfg : nullptr;
}

HpetInfo hpet() {
    return the_hpet;
}

}  // namespace valk::acpi
