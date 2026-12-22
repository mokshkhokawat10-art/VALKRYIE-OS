// Compile-time checks of the AHCI structures and the command FIS (ROADMAP
// 11.8-11.9, include/drivers/ahci.hpp). Nothing here runs.

#include <stddef.h>
#include <stdint.h>

#include "drivers/ahci.hpp"

namespace valk::drivers::ahci {

namespace {

// CAP (3.1.1): NP and NCS are counts minus one.
static_assert(cap_ports(0x0000'0005) == 6 && cap_slots(0x0000'1F00) == 32);
static_assert(cap_ports(0xC734'FF05) == 6 && cap_slots(0xC734'FF05) == 32,
              "an ICH9-like CAP: 6 ports, 32 slots");
static_assert(cap_ports(0x0000'001F) == 32 && cap_slots(0) == 1);

// Port registers (3.3): port i at 0x100 + 0x80 * i.
static_assert(port_offset(0) == 0x100 && port_offset(5) == 0x380 && port_offset(31) == 0x1080);
static_assert(cmd_current_slot(0x0000'1F00) == 31 && cmd_current_slot(0x0000'0C17) == 12);

// Signatures (3.3.9).
static_assert(classify(0x0000'0101) == Signature::kAta);
static_assert(classify(0xEB14'0101) == Signature::kAtapi);
static_assert(classify(0x9669'0101) == Signature::kMultiplier);
static_assert(classify(0xFFFF'FFFF) == Signature::kUnknown);
static_assert(ssts_detection(0x0000'0113) == kDetPresent && ssts_detection(0x100) == kDetNone);
static_assert(tfd_error(0x0000'0451) == 0x04, "ABRT in the error register");

// Fatal errors stop the list; completions and link changes do not.
static_assert((kIsFatal & kIsTaskFile) != 0 && (kIsFatal & kIsD2hRegister) == 0 &&
              (kIsFatal & kIsPhyChange) == 0);
static_assert((kIsEnabled & kIsFatal) == kIsFatal && (kIsEnabled & kIsD2hRegister) != 0);

// Command header DW0 (4.2.2): CFL 5, W, PRDTL.
static_assert(header_flags(kH2dFisDwords, false, 1) == 0x0001'0005);
static_assert(header_flags(kH2dFisDwords, true, 1) == 0x0001'0045);
static_assert(header_flags(kH2dFisDwords, false, 0) == 0x0000'0005, "FLUSH: no PRD");

// PRD byte counts (4.2.3.3): count - 1, I in bit 31.
static_assert(prd_count(512, false) == 511 && prd_count(16384, true) == (0x8000'0000u | 16383));
static_assert(prd_count(kPrdMaxBytes, false) == 0x3F'FFFF);

// The register host-to-device FIS (SATA 10.5.6).
constexpr H2dFis kRead48 = h2d_fis(kAtaReadDmaExt, 0x0000'1234'5678'9ABCull, 32, true, true);
static_assert(kRead48.m_bytes[0] == 0x27 && kRead48.m_bytes[1] == 0x80 &&
              kRead48.m_bytes[2] == 0x25);
static_assert(kRead48.m_bytes[4] == 0xBC && kRead48.m_bytes[5] == 0x9A &&
              kRead48.m_bytes[6] == 0x78 && kRead48.m_bytes[8] == 0x56 &&
              kRead48.m_bytes[9] == 0x34 && kRead48.m_bytes[10] == 0x12,
              "LBA bytes 0-2, then 3-5");
static_assert(kRead48.m_bytes[7] == kDeviceLba && kRead48.m_bytes[12] == 32 &&
              kRead48.m_bytes[13] == 0);

constexpr H2dFis kWrite28 = h2d_fis(kAtaWriteDma, 0x0ABC'DEF1, 256, false, true);
static_assert(kWrite28.m_bytes[7] == (kDeviceLba | 0x0A), "LBA28: bits 24-27 in the device byte");
static_assert(kWrite28.m_bytes[8] == 0 && kWrite28.m_bytes[12] == 0 && kWrite28.m_bytes[13] == 1,
              "256 sectors: count 0x100 (LBA28 devices read the low byte 0 as 256)");

constexpr H2dFis kIdentify = h2d_fis(kAtaIdentify, 0, 0, false, false);
static_assert(kIdentify.m_bytes[2] == 0xEC && kIdentify.m_bytes[7] == 0 &&
              kIdentify.m_bytes[12] == 0);

// Addressing limits.
static_assert(command_fits(0, 1, false) && command_fits((1u << 28) - 256, 256, false));
static_assert(!command_fits((1u << 28) - 255, 256, false) && !command_fits(0, 257, false));
static_assert(command_fits(uint64_t{1} << 40, 65536, true) && !command_fits(0, 0, true));
static_assert(!command_fits((uint64_t{1} << 48) - 1, 2, true));

}  // namespace

}  // namespace valk::drivers::ahci
