#pragma once

// The AHCI driver (ROADMAP 11.8-11.9, ARCHITECTURE.md §7): a SATA controller
// in AHCI mode (PCI class 01:06:01) and the ATA disks on its ports, as block
// devices of the storage registry, sata0, sata1, ...
//
//   attach()   ABAR (BAR5) mapped; AHCI mode (GHC.AE), the BIOS/OS handoff
//              when the HBA offers it, an HBA reset; MSI (else INTx, else
//              polling); every implemented port stopped, its command list and
//              received-FIS area set up, the link and the device signature
//              read; ATA disks started and identified (IDENTIFY DEVICE, the
//              PIO ATA driver's parser, drivers/ata_identify.hpp), then
//              registered (add_disk()). ATAPI, port multipliers and enclosure
//              bridges are logged and left alone.
//   I/O        READ/WRITE DMA EXT (LBA48; READ/WRITE DMA for LBA28-only disks)
//              and FLUSH CACHE through the shared request engine
//              (drivers/request_queue.hpp): up to 8 command slots per port, each
//              with one PRD entry into its 16 KiB bounce buffer below 4 GiB.
//              Non-queued commands: the HBA runs a port's issued slots one after
//              another (no NCQ). Completion by the port's interrupt (DHRS, PSS,
//              DSS, SDBS) or PxCI polling.
//   errors     a task-file error, a host bus or interface error stops the
//              port's command list: the waiting thread recovers it (ST off,
//              errors cleared, a COMRESET if the device stays busy, ST on), and
//              the commands not finished fail with kIoError. A command not back
//              within 8 s (flush 30 s) leads to the same with a COMRESET; a port
//              whose link does not come back goes offline.
//   detach()   refused while a disk or partition is in use; else the disks
//              are unregistered, every port stopped, interrupts off.
//
// The register layouts and the FIS below are constexpr and checked at compile
// time (drivers/ahci/ahci_checks.cpp). Source: Serial ATA AHCI 1.3.1 (2011):
// 3.1 HBA registers, 3.3 port registers, 4.2 system memory structures, 6.2
// error recovery, 10.1 software initialization, 10.6 BIOS/OS handoff; Serial
// ATA 3.x 10.5.6 (the register host-to-device FIS).

#include <stddef.h>
#include <stdint.h>

#include "drivers/driver.hpp"
#include "lib/string_view.hpp"

namespace valk::drivers::ahci {

[[nodiscard]] Driver& driver();

// ---- HBA registers (3.1) ------------------------------------------------------------------

inline constexpr uint8_t kAbarIndex = 5;  // BAR5
inline constexpr size_t kCap = 0x00;
inline constexpr size_t kGhc = 0x04;
inline constexpr size_t kIs = 0x08;
inline constexpr size_t kPi = 0x0C;
inline constexpr size_t kVs = 0x10;
inline constexpr size_t kCap2 = 0x24;
inline constexpr size_t kBohc = 0x28;

inline constexpr uint32_t kCapS64a = 1u << 31;   // 64-bit addressing
inline constexpr uint32_t kCapSncq = 1u << 30;   // native command queuing (not used)
inline constexpr uint32_t kCapSss = 1u << 27;    // staggered spin-up: SUD per port
inline constexpr uint32_t kCapSclo = 1u << 24;   // command list override
inline constexpr uint32_t kCapSam = 1u << 18;    // AHCI only: AE is read-only 1

[[nodiscard]] constexpr uint32_t cap_ports(uint32_t cap) {
    return (cap & 0x1F) + 1;
}
[[nodiscard]] constexpr uint32_t cap_slots(uint32_t cap) {
    return ((cap >> 8) & 0x1F) + 1;
}

inline constexpr uint32_t kGhcReset = 1u << 0;  // HR
inline constexpr uint32_t kGhcInterruptEnable = 1u << 1;
inline constexpr uint32_t kGhcAhciEnable = 1u << 31;

inline constexpr uint32_t kCap2BiosHandoff = 1u << 0;  // BOH
inline constexpr uint32_t kBohcBiosOwned = 1u << 0;    // BOS
inline constexpr uint32_t kBohcOsOwned = 1u << 1;      // OOS
inline constexpr uint32_t kBohcBiosBusy = 1u << 4;     // BB

// ---- Port registers (3.3) -----------------------------------------------------------------

inline constexpr size_t kPortBase = 0x100;
inline constexpr size_t kPortStride = 0x80;
inline constexpr uint32_t kMaxPortIndex = 32;

[[nodiscard]] constexpr size_t port_offset(uint32_t port) {
    return kPortBase + kPortStride * port;
}

inline constexpr size_t kPxClb = 0x00;
inline constexpr size_t kPxClbu = 0x04;
inline constexpr size_t kPxFb = 0x08;
inline constexpr size_t kPxFbu = 0x0C;
inline constexpr size_t kPxIs = 0x10;
inline constexpr size_t kPxIe = 0x14;
inline constexpr size_t kPxCmd = 0x18;
inline constexpr size_t kPxTfd = 0x20;
inline constexpr size_t kPxSig = 0x24;
inline constexpr size_t kPxSsts = 0x28;
inline constexpr size_t kPxSctl = 0x2C;
inline constexpr size_t kPxSerr = 0x30;
inline constexpr size_t kPxSact = 0x34;
inline constexpr size_t kPxCi = 0x38;

inline constexpr uint32_t kCmdStart = 1u << 0;            // ST
inline constexpr uint32_t kCmdSpinUp = 1u << 1;           // SUD
inline constexpr uint32_t kCmdPowerOn = 1u << 2;          // POD
inline constexpr uint32_t kCmdListOverride = 1u << 3;     // CLO
inline constexpr uint32_t kCmdFisReceive = 1u << 4;       // FRE
inline constexpr uint32_t kCmdFisRunning = 1u << 14;      // FR
inline constexpr uint32_t kCmdListRunning = 1u << 15;     // CR

[[nodiscard]] constexpr uint32_t cmd_current_slot(uint32_t cmd) {
    return (cmd >> 8) & 0x1F;  // CCS
}

// PxIS / PxIE.
inline constexpr uint32_t kIsD2hRegister = 1u << 0;   // DHRS
inline constexpr uint32_t kIsPioSetup = 1u << 1;      // PSS
inline constexpr uint32_t kIsDmaSetup = 1u << 2;      // DSS
inline constexpr uint32_t kIsSetDeviceBits = 1u << 3; // SDBS
inline constexpr uint32_t kIsUnknownFis = 1u << 4;    // UFS
inline constexpr uint32_t kIsDescriptorDone = 1u << 5;  // DPS
inline constexpr uint32_t kIsPortChange = 1u << 6;    // PCS
inline constexpr uint32_t kIsPhyChange = 1u << 22;    // PRCS
inline constexpr uint32_t kIsOverflow = 1u << 24;     // OFS
inline constexpr uint32_t kIsInterfaceNonFatal = 1u << 26;  // INFS
inline constexpr uint32_t kIsInterfaceFatal = 1u << 27;     // IFS
inline constexpr uint32_t kIsHostBusData = 1u << 28;        // HBDS
inline constexpr uint32_t kIsHostBusFatal = 1u << 29;       // HBFS
inline constexpr uint32_t kIsTaskFile = 1u << 30;           // TFES

// The conditions after which the port's command list has stopped (6.1.2).
inline constexpr uint32_t kIsFatal = kIsTaskFile | kIsHostBusFatal | kIsHostBusData |
                                     kIsInterfaceFatal;
// What raises the port's interrupt: completions, errors, link changes.
inline constexpr uint32_t kIsEnabled = kIsD2hRegister | kIsPioSetup | kIsDmaSetup |
                                       kIsSetDeviceBits | kIsUnknownFis | kIsDescriptorDone |
                                       kIsPortChange | kIsPhyChange | kIsOverflow |
                                       kIsInterfaceNonFatal | kIsFatal;

// PxTFD: the device's status (bits 0-7) and error (8-15) registers.
inline constexpr uint32_t kTfdError = 1u << 0;
inline constexpr uint32_t kTfdDrq = 1u << 3;
inline constexpr uint32_t kTfdBusy = 1u << 7;

[[nodiscard]] constexpr uint8_t tfd_error(uint32_t tfd) {
    return static_cast<uint8_t>(tfd >> 8);
}

// PxSSTS / PxSCTL: device detection.
[[nodiscard]] constexpr uint32_t ssts_detection(uint32_t ssts) {
    return ssts & 0xF;
}
inline constexpr uint32_t kDetNone = 0;
inline constexpr uint32_t kDetNoPhy = 1;  // a device, no communication
inline constexpr uint32_t kDetPresent = 3;  // a device, the link up
inline constexpr uint32_t kDetOffline = 4;
inline constexpr uint32_t kSctlDetMask = 0xF;
inline constexpr uint32_t kSctlComreset = 1;

// PxSIG after the device's first D2H register FIS.
enum class Signature : uint8_t {
    kAta,
    kAtapi,
    kEnclosure,  // SEMB
    kMultiplier,  // a port multiplier
    kUnknown,
};

[[nodiscard]] constexpr Signature classify(uint32_t sig) {
    switch (sig) {
    case 0x0000'0101:
        return Signature::kAta;
    case 0xEB14'0101:
        return Signature::kAtapi;
    case 0xC33C'0101:
        return Signature::kEnclosure;
    case 0x9669'0101:
        return Signature::kMultiplier;
    default:
        return Signature::kUnknown;
    }
}

[[nodiscard]] constexpr lib::StringView signature_name(Signature signature) {
    switch (signature) {
    case Signature::kAta:
        return "ATA disk";
    case Signature::kAtapi:
        return "ATAPI device";
    case Signature::kEnclosure:
        return "enclosure bridge (SEMB)";
    case Signature::kMultiplier:
        return "port multiplier";
    case Signature::kUnknown:
        return "unknown device";
    }
    return "unknown device";
}

// ---- System memory structures (4.2) --------------------------------------------------------

inline constexpr size_t kCommandListBytes = 1024;  // 32 headers of 32 bytes, 1 KiB-aligned
inline constexpr size_t kCommandHeaderBytes = 32;
inline constexpr size_t kReceivedFisBytes = 256;   // 256-byte aligned
inline constexpr size_t kCommandTableHeader = 0x80;  // CFIS, ACMD, reserved; then the PRDT
inline constexpr size_t kPrdEntryBytes = 16;
inline constexpr uint32_t kPrdMaxBytes = 4u << 20;  // one entry moves at most 4 MiB

// Command header DW0 (4.2.2): CFL in dwords, W(rite), PRDTL.
inline constexpr uint32_t kHeaderWrite = 1u << 6;

[[nodiscard]] constexpr uint32_t header_flags(uint32_t fis_dwords, bool write,
                                              uint32_t prd_entries) {
    return (fis_dwords & 0x1F) | (write ? kHeaderWrite : 0) | (prd_entries << 16);
}

// A PRD entry's DW3 (4.2.3.3): the byte count minus one (bit 0 set: an even
// count), and interrupt on completion.
[[nodiscard]] constexpr uint32_t prd_count(uint32_t bytes, bool interrupt) {
    return ((bytes - 1) & 0x3F'FFFF) | (interrupt ? 1u << 31 : 0);
}

// ---- The register host-to-device FIS (SATA 10.5.6) ------------------------------------------

inline constexpr size_t kH2dFisBytes = 20;
inline constexpr uint32_t kH2dFisDwords = 5;
inline constexpr uint8_t kFisTypeH2d = 0x27;
inline constexpr uint8_t kFisCommand = 0x80;  // C: the command register is written

// ATA commands (ACS-3).
inline constexpr uint8_t kAtaReadDma = 0xC8;
inline constexpr uint8_t kAtaWriteDma = 0xCA;
inline constexpr uint8_t kAtaReadDmaExt = 0x25;
inline constexpr uint8_t kAtaWriteDmaExt = 0x35;
inline constexpr uint8_t kAtaFlushCache = 0xE7;
inline constexpr uint8_t kAtaFlushCacheExt = 0xEA;
inline constexpr uint8_t kAtaIdentify = 0xEC;
inline constexpr uint8_t kDeviceLba = 0x40;  // the device register's LBA bit

struct H2dFis {
    uint8_t m_bytes[kH2dFisBytes] = {};
};

// A command FIS: `command` with `count` sectors from `lba`. `lba48` puts the
// address in six bytes; otherwise bits 24-27 go into the device register (an
// LBA28 command). A count of 0 means 65536 (LBA48) or 256 (LBA28).
[[nodiscard]] constexpr H2dFis h2d_fis(uint8_t command, uint64_t lba, uint32_t count,
                                       bool lba48, bool lba_mode) {
    H2dFis fis;
    fis.m_bytes[0] = kFisTypeH2d;
    fis.m_bytes[1] = kFisCommand;
    fis.m_bytes[2] = command;
    fis.m_bytes[4] = static_cast<uint8_t>(lba);
    fis.m_bytes[5] = static_cast<uint8_t>(lba >> 8);
    fis.m_bytes[6] = static_cast<uint8_t>(lba >> 16);
    if (lba48) {
        fis.m_bytes[7] = lba_mode ? kDeviceLba : 0;
        fis.m_bytes[8] = static_cast<uint8_t>(lba >> 24);
        fis.m_bytes[9] = static_cast<uint8_t>(lba >> 32);
        fis.m_bytes[10] = static_cast<uint8_t>(lba >> 40);
    } else {
        fis.m_bytes[7] = static_cast<uint8_t>((lba_mode ? kDeviceLba : 0) | ((lba >> 24) & 0x0F));
    }
    fis.m_bytes[12] = static_cast<uint8_t>(count);
    fis.m_bytes[13] = static_cast<uint8_t>(count >> 8);
    return fis;
}

// Whether `count` sectors from `lba` fit one command of the disk's addressing:
// LBA48 up to 2^48 sectors, 65536 per command; LBA28 below 2^28, 256 per command.
[[nodiscard]] constexpr bool command_fits(uint64_t lba, uint32_t count, bool lba48) {
    const uint64_t limit = lba48 ? uint64_t{1} << 48 : uint64_t{1} << 28;
    const uint32_t max_count = lba48 ? 65536 : 256;
    return count >= 1 && count <= max_count && lba < limit && count <= limit - lba;
}

}  // namespace valk::drivers::ahci
