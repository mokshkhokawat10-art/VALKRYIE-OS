// Compile-time checks of the ACPI parsers (ROADMAP 10.5, 10.6): sample tables
// built at compile time, with their checksums, shaped like the ones QEMU's
// firmware (SeaBIOS, OVMF) provides. Compiled with the kernel like the other
// *_checks.cpp; nothing here runs.

#include <stddef.h>
#include <stdint.h>

#include "acpi/aml.hpp"
#include "acpi/tables.hpp"

namespace valk::acpi {

namespace {

template <size_t N>
struct Sample {
    uint8_t m[N] = {};

    constexpr void put8(size_t at, uint8_t v) { m[at] = v; }
    constexpr void put16(size_t at, uint16_t v) {
        m[at] = static_cast<uint8_t>(v);
        m[at + 1] = static_cast<uint8_t>(v >> 8);
    }
    constexpr void put32(size_t at, uint32_t v) {
        put16(at, static_cast<uint16_t>(v));
        put16(at + 2, static_cast<uint16_t>(v >> 16));
    }
    constexpr void put64(size_t at, uint64_t v) {
        put32(at, static_cast<uint32_t>(v));
        put32(at + 4, static_cast<uint32_t>(v >> 32));
    }
    constexpr void text(size_t at, const char* s) {
        for (size_t i = 0; s[i] != '\0'; ++i) {
            m[at + i] = static_cast<uint8_t>(s[i]);
        }
    }
    // Sets the byte at `at` so that the first `count` bytes sum to 0.
    constexpr void checksum(size_t at, size_t count) {
        m[at] = 0;
        uint8_t sum = 0;
        for (size_t i = 0; i < count; ++i) {
            sum = static_cast<uint8_t>(sum + m[i]);
        }
        m[at] = static_cast<uint8_t>(0x100 - sum);
    }
    // A system description header for a table of N bytes.
    constexpr void header(const char* signature, uint8_t revision) {
        text(0, signature);
        put32(4, static_cast<uint32_t>(N));
        put8(8, revision);
        text(10, "BOCHS ");
        text(16, "BXPC    ");
        put32(24, 1);
        text(28, "BXPC");
        put32(32, 1);
    }
    constexpr void seal() { checksum(9, N); }
    [[nodiscard]] constexpr Bytes bytes() const { return Bytes{m, N}; }
};

// ---- RSDP ----------------------------------------------------------------------------------

consteval Sample<20> rsdp_v1() {
    Sample<20> s;
    s.text(0, "RSD PTR ");
    s.text(9, "BOCHS ");
    s.put8(15, 0);
    s.put32(16, 0x0FFE'2314u);
    s.checksum(8, 20);
    return s;
}

consteval Sample<36> rsdp_v2() {
    Sample<36> s;
    s.text(0, "RSD PTR ");
    s.text(9, "OVMF  ");
    s.put8(15, 2);
    s.put32(16, 0x7FB7'E014u);
    s.put32(20, 36);
    s.put64(24, 0x7FB7'E0E8u);
    s.checksum(8, 20);
    s.checksum(32, 36);
    return s;
}

consteval bool rsdp_v1_parses() {
    const Sample<20> s = rsdp_v1();
    Rsdp out;
    return parse_rsdp(s.bytes(), out) == Status::kOk && out.m_revision == 0 &&
           out.m_rsdt == 0x0FFE'2314u && out.m_xsdt == 0 && out.m_oem_id[0] == 'B' &&
           out.m_oem_id[6] == '\0';
}
static_assert(rsdp_v1_parses());

consteval bool rsdp_v2_parses() {
    const Sample<36> s = rsdp_v2();
    Rsdp out;
    return parse_rsdp(s.bytes(), out) == Status::kOk && out.m_revision == 2 &&
           out.m_xsdt == 0x7FB7'E0E8u && out.m_length == 36;
}
static_assert(rsdp_v2_parses());

consteval Status rsdp_with_bad_checksum() {
    Sample<20> s = rsdp_v1();
    s.m[16] ^= 1;
    Rsdp out;
    return parse_rsdp(s.bytes(), out);
}
static_assert(rsdp_with_bad_checksum() == Status::kBadChecksum);

consteval Status rsdp_truncated_v2() {
    const Sample<36> s = rsdp_v2();
    Rsdp out;
    return parse_rsdp(Bytes{s.m, 24}, out);
}
static_assert(rsdp_truncated_v2() == Status::kTooShort);

// ---- Header, RSDT, XSDT ----------------------------------------------------------------------

consteval Sample<44> rsdt() {
    Sample<44> s;
    s.header("RSDT", 1);
    s.put32(36, 0x0FFE'21C8u);
    s.put32(40, 0x0FFE'2250u);
    s.seal();
    return s;
}

consteval bool rsdt_parses() {
    const Sample<44> s = rsdt();
    Header h;
    return parse_header(s.bytes(), h) == Status::kOk && h.m_length == 44 &&
           h.m_signature[0] == 'R' && h.m_signature[4] == '\0' && checksum_ok(s.bytes()) &&
           root_entry_count(s.bytes(), false) == 2 &&
           root_entry(s.bytes(), 1, false) == 0x0FFE'2250u &&
           root_entry_count(s.bytes(), true) == 1;
}
static_assert(rsdt_parses());

consteval Status header_with_short_length() {
    Sample<44> s = rsdt();
    s.put32(4, 20);
    Header h;
    return parse_header(s.bytes(), h);
}
static_assert(header_with_short_length() == Status::kBadLength);

// ---- FADT ------------------------------------------------------------------------------------

// QEMU's i440FX FADT (revision 1, 116 bytes): PIIX4 PM at 0x600.
consteval Sample<116> fadt_v1() {
    Sample<116> s;
    s.header("FACP", 1);
    s.put32(36, 0x0FFE'0000u);  // FACS
    s.put32(40, 0x0FFE'0040u);  // DSDT
    s.put16(46, 9);
    s.put32(48, 0xB2);
    s.put8(52, 0xF1);
    s.put8(53, 0xF0);
    s.put32(56, 0x600);
    s.put32(64, 0x604);
    s.put32(76, 0x608);
    s.put32(80, 0xAFE0);
    s.put8(88, 4);
    s.put8(89, 2);
    s.put8(91, 4);
    s.put8(92, 4);
    s.put8(108, 0x32);
    s.put32(112, 0x0000'80A5u);
    s.seal();
    return s;
}

consteval bool fadt_v1_parses() {
    const Sample<116> s = fadt_v1();
    Fadt f;
    return parse_fadt(s.bytes(), f) == Status::kOk && f.m_sci_interrupt == 9 &&
           f.m_smi_command == 0xB2 && f.m_acpi_enable == 0xF1 && f.m_dsdt == 0x0FFE'0040u &&
           f.m_pm1a_event.is_io() && f.m_pm1a_event.m_address == 0x600 &&
           f.m_pm1a_event.m_bit_width == 32 && f.m_pm1a_control.m_address == 0x604 &&
           f.m_pm1a_control.m_bit_width == 16 && !f.m_pm1b_control.present() &&
           f.m_pm_timer.m_address == 0x608 && f.m_gpe0.m_address == 0xAFE0 &&
           f.m_century == 0x32 && !f.m_has_reset_register &&
           (f.m_flags & kFadtTimerIs32Bit) == 0;
}
static_assert(fadt_v1_parses());

// An ACPI 2.0 FADT with a reset register and X_ fields that override the
// 32-bit ones (Q35: ICH9 PM at 0x600, reset through port 0xCF9).
consteval Sample<244> fadt_v3() {
    Sample<244> s;
    s.header("FACP", 3);
    s.put32(40, 0x0FFE'0040u);
    s.put16(46, 9);
    s.put32(56, 0xB000);  // superseded by X_PM1a_EVT_BLK
    s.put8(88, 4);
    s.put8(89, 2);
    s.put32(112, kFadtResetRegisterSupported | kFadtTimerIs32Bit);
    s.put8(116, 1);   // reset register: I/O
    s.put8(117, 8);
    s.put64(120, 0xCF9);
    s.put8(128, 0x0F);
    s.put64(140, 0x7FB7'0000u);  // X_DSDT
    s.put8(148, 1);  // X_PM1a_EVT_BLK
    s.put8(149, 32);
    s.put64(152, 0x600);
    s.seal();
    return s;
}

consteval bool fadt_v3_parses() {
    const Sample<244> s = fadt_v3();
    Fadt f;
    return parse_fadt(s.bytes(), f) == Status::kOk && f.m_revision == 3 &&
           f.m_has_reset_register && f.m_reset_register.is_io() &&
           f.m_reset_register.m_address == 0xCF9 && f.m_reset_value == 0x0F &&
           f.m_dsdt == 0x7FB7'0000u && f.m_pm1a_event.m_address == 0x600 &&
           (f.m_flags & kFadtTimerIs32Bit) != 0;
}
static_assert(fadt_v3_parses());

consteval Status fadt_too_short() {
    const Sample<116> s = fadt_v1();
    Fadt f;
    return parse_fadt(Bytes{s.m, 100}, f);
}
static_assert(fadt_too_short() == Status::kTooShort);

// ---- MADT ------------------------------------------------------------------------------------

// One processor, one I/O APIC, two overrides (IRQ0 -> GSI 2; IRQ9 level, active
// high), LINT1 NMI on every processor.
consteval Sample<90> madt() {
    Sample<90> s;
    s.header("APIC", 1);
    s.put32(36, 0xFEE0'0000u);
    s.put32(40, kMadtPcAtCompatible);
    size_t at = 44;
    s.put8(at, 0);  // local APIC
    s.put8(at + 1, 8);
    s.put8(at + 2, 0);
    s.put8(at + 3, 0);
    s.put32(at + 4, 1);
    at += 8;
    s.put8(at, 1);  // I/O APIC
    s.put8(at + 1, 12);
    s.put8(at + 2, 0);
    s.put32(at + 4, 0xFEC0'0000u);
    s.put32(at + 8, 0);
    at += 12;
    s.put8(at, 2);  // override
    s.put8(at + 1, 10);
    s.put8(at + 3, 0);
    s.put32(at + 4, 2);
    s.put16(at + 8, 0);
    at += 10;
    s.put8(at, 2);
    s.put8(at + 1, 10);
    s.put8(at + 3, 9);
    s.put32(at + 4, 9);
    s.put16(at + 8, 0x000D);
    at += 10;
    s.put8(at, 4);  // local APIC NMI
    s.put8(at + 1, 6);
    s.put8(at + 2, 0xFF);
    s.put16(at + 3, 0);
    s.put8(at + 5, 1);
    s.seal();
    return s;
}

consteval bool madt_parses() {
    const Sample<90> s = madt();
    Madt m;
    return parse_madt(s.bytes(), m) == Status::kOk && m.m_local_apic_address == 0xFEE0'0000u &&
           m.m_cpu_count == 1 && m.enabled_cpus() == 1 && m.m_cpus[0].m_apic_id == 0 &&
           m.m_io_apic_count == 1 && m.m_io_apics[0].m_address == 0xFEC0'0000u &&
           m.m_override_count == 2 && isa_irq_to_gsi(m, 0) == 2 && isa_irq_to_gsi(m, 1) == 1 &&
           inti_trigger_name(m.m_overrides[1].m_flags) == "level" &&
           inti_polarity_name(m.m_overrides[1].m_flags) == "active high" &&
           m.m_local_nmi_count == 1 && m.m_local_nmis[0].m_lint == 1 && !m.m_truncated;
}
static_assert(madt_parses());

consteval Status madt_with_overlong_entry() {
    Sample<90> s = madt();
    s.put8(84 + 1, 40);  // the NMI entry claims to run past the table
    Madt m;
    return parse_madt(s.bytes(), m);
}
static_assert(madt_with_overlong_entry() == Status::kBadLength);

// ---- MCFG and HPET ---------------------------------------------------------------------------

consteval bool mcfg_parses() {
    Sample<60> s;
    s.header("MCFG", 1);
    s.put64(44, 0xB000'0000u);
    s.put16(52, 0);
    s.put8(54, 0);
    s.put8(55, 0xFF);
    s.seal();
    Mcfg m;
    return parse_mcfg(s.bytes(), m) == Status::kOk && m.m_count == 1 &&
           m.m_entries[0].m_base == 0xB000'0000u && m.m_entries[0].m_end_bus == 0xFF;
}
static_assert(mcfg_parses());

consteval bool hpet_parses() {
    Sample<56> s;
    s.header("HPET", 1);
    s.put32(36, 0x8086'A201u);
    s.put8(40, 0);  // memory
    s.put8(41, 64);
    s.put64(44, 0xFED0'0000u);
    s.put16(53, 0x80);
    s.seal();
    HpetTable h;
    return parse_hpet(s.bytes(), h) == Status::kOk && h.m_address.m_address == 0xFED0'0000u &&
           h.m_minimum_tick == 0x80 && h.m_block_id == 0x8086'A201u;
}
static_assert(hpet_parses());

// ---- AML: the sleep types (ROADMAP 10.6) -----------------------------------------------------

// QEMU's DSDT: Name (_S5, Package (0x04) {Zero, Zero, Zero, Zero}).
constexpr uint8_t kQemuS5[] = {0x10, 0x08, 0x5F, 0x53, 0x35, 0x5F, 0x12, 0x06,
                               0x04, 0x00, 0x00, 0x00, 0x00, 0x5B};
// Name (\_S3, Package (0x04) {0x05, 0x05, Zero, Zero}), from the root.
constexpr uint8_t kRootS3[] = {0x00, 0x08, 0x5C, 0x5F, 0x53, 0x33, 0x5F, 0x12, 0x0A,
                               0x04, 0x0A, 0x05, 0x0A, 0x05, 0x00, 0x00};
// A method called _S5_ (MethodOp 0x14) is not a sleep package.
constexpr uint8_t kMethodS5[] = {0x00, 0x14, 0x5F, 0x53, 0x35, 0x5F, 0x12, 0x06,
                                 0x04, 0x00, 0x00, 0x00, 0x00, 0x00};
// A two-byte PkgLength and Word constants: {0x0107 & 7, One}.
constexpr uint8_t kWideS4[] = {0x08, 0x5F, 0x53, 0x34, 0x5F, 0x12, 0x40, 0x01, 0x02,
                               0x0B, 0x07, 0x01, 0x01, 0x00};

consteval bool sleep_types_found() {
    SleepType s5;
    SleepType s3;
    SleepType s4;
    SleepType none;
    return find_sleep_type(lib::Span<const uint8_t>{kQemuS5}, 5, s5) && s5.m_a == 0 &&
           s5.m_b == 0 && find_sleep_type(lib::Span<const uint8_t>{kRootS3}, 3, s3) &&
           s3.m_a == 5 && s3.m_b == 5 &&
           !find_sleep_type(lib::Span<const uint8_t>{kRootS3}, 5, none) &&
           !find_sleep_type(lib::Span<const uint8_t>{kMethodS5}, 5, none) &&
           find_sleep_type(lib::Span<const uint8_t>{kWideS4}, 4, s4) && s4.m_a == 7 &&
           s4.m_b == 1;
}
static_assert(sleep_types_found());

}  // namespace

}  // namespace valk::acpi
