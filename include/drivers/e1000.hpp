#pragma once

// The Intel 8254x ("e1000") Ethernet driver (ROADMAP 12.3, ARCHITECTURE.md §7):
// QEMU's default NIC, the 82540EM (8086:100E), and the 82545EM (8086:100F).
//
//   attach()   BAR0's registers mapped; a device reset; the MAC address from the
//              receive address registers (or the EEPROM); the link set up
//              (CTRL.SLU, auto-speed); 64 receive descriptors with 2 KiB buffers
//              and 32 transmit descriptors with 2 KiB buffers, all in DMA memory
//              below 4 GiB that only the driver owns; MSI if the function has
//              it, else INTx (QEMU's 82540EM has no MSI capability), else
//              polling; the interface registered with the network stack (eth0).
//   receive    the stack copies each frame out of its buffer, then gives the
//              descriptor back (RDT). Frames the device marks bad, frames split
//              over descriptors (larger than 2 KiB) are dropped and counted.
//   transmit   a frame is copied into the next free descriptor's buffer (DD set:
//              the device is done with it), IFCS (the device adds the CRC), RS,
//              EOP; short frames are padded by the device (TCTL.PSP). A full
//              ring is reported, not waited for.
//   interrupt  ICR is read (which clears it); a cause of this device (receive
//              timer, overrun, descriptor minimum, link change) wakes the stack.
//              Nothing else happens in interrupt context.
//   detach()   the interface unregistered, the device reset, interrupt and
//              memory given back. attach() again registers it as eth0 again.
//
// No checksum or segmentation offload, no jumbo frames, no VLANs, no
// multicast filter beyond broadcast. Source: Intel PCI/PCI-X Family of Gigabit
// Ethernet Controllers Software Developer's Manual (8254x), rev. 4.0: 13
// (registers), 3.2 (receive descriptors), 3.3 (transmit descriptors), 14.4-14.5
// (initialization).

#include <stddef.h>
#include <stdint.h>

#include "drivers/driver.hpp"

namespace valk::drivers::e1000 {

[[nodiscard]] Driver& driver();

// ---- Registers (13) ---------------------------------------------------------------------------

inline constexpr size_t kCtrl = 0x0000;
inline constexpr size_t kStatus = 0x0008;
inline constexpr size_t kEerd = 0x0014;
inline constexpr size_t kIcr = 0x00C0;
inline constexpr size_t kItr = 0x00C4;
inline constexpr size_t kIms = 0x00D0;
inline constexpr size_t kImc = 0x00D8;
inline constexpr size_t kRctl = 0x0100;
inline constexpr size_t kTctl = 0x0400;
inline constexpr size_t kTipg = 0x0410;
inline constexpr size_t kRdbal = 0x2800;
inline constexpr size_t kRdbah = 0x2804;
inline constexpr size_t kRdlen = 0x2808;
inline constexpr size_t kRdh = 0x2810;
inline constexpr size_t kRdt = 0x2818;
inline constexpr size_t kRdtr = 0x2820;
inline constexpr size_t kTdbal = 0x3800;
inline constexpr size_t kTdbah = 0x3804;
inline constexpr size_t kTdlen = 0x3808;
inline constexpr size_t kTdh = 0x3810;
inline constexpr size_t kTdt = 0x3818;
inline constexpr size_t kMpc = 0x4010;  // missed packets, cleared on read
inline constexpr size_t kMta = 0x5200;  // 128 registers
inline constexpr size_t kRal0 = 0x5400;
inline constexpr size_t kRah0 = 0x5404;
inline constexpr size_t kRegisterWindow = 0x20000;  // BAR0: 128 KiB

inline constexpr uint32_t kCtrlFullDuplex = 1u << 0;
inline constexpr uint32_t kCtrlLinkReset = 1u << 3;
inline constexpr uint32_t kCtrlAutoSpeed = 1u << 5;
inline constexpr uint32_t kCtrlSetLinkUp = 1u << 6;
inline constexpr uint32_t kCtrlReset = 1u << 26;
inline constexpr uint32_t kCtrlPhyReset = 1u << 31;

inline constexpr uint32_t kStatusFullDuplex = 1u << 0;
inline constexpr uint32_t kStatusLinkUp = 1u << 1;

// STATUS bits 7:6.
[[nodiscard]] constexpr uint32_t status_speed_mbps(uint32_t status) {
    switch ((status >> 6) & 3) {
    case 0:
        return 10;
    case 1:
        return 100;
    default:
        return 1000;
    }
}

inline constexpr uint32_t kEerdStart = 1u << 0;
inline constexpr uint32_t kEerdDone = 1u << 4;

[[nodiscard]] constexpr uint32_t eerd_read(uint32_t word) {
    return (word << 8) | kEerdStart;
}

// ICR / IMS causes.
inline constexpr uint32_t kIntTxDescWritten = 1u << 0;
inline constexpr uint32_t kIntLinkChange = 1u << 2;
inline constexpr uint32_t kIntRxDescMinimum = 1u << 4;
inline constexpr uint32_t kIntRxOverrun = 1u << 6;
inline constexpr uint32_t kIntRxTimer = 1u << 7;
inline constexpr uint32_t kIntEnabled =
    kIntLinkChange | kIntRxDescMinimum | kIntRxOverrun | kIntRxTimer;

inline constexpr uint32_t kRctlEnable = 1u << 1;
inline constexpr uint32_t kRctlBroadcast = 1u << 15;  // BAM
inline constexpr uint32_t kRctlStripCrc = 1u << 26;   // SECRC
// BSIZE 00 with BSEX 0: 2048-byte receive buffers; no long packets (LPE 0).

inline constexpr uint32_t kTctlEnable = 1u << 1;
inline constexpr uint32_t kTctlPadShort = 1u << 3;
[[nodiscard]] constexpr uint32_t tctl(uint32_t collision_threshold, uint32_t collision_distance) {
    return kTctlEnable | kTctlPadShort | (collision_threshold << 4) | (collision_distance << 12);
}
// 13.4.34: IPGT 10, IPGR1 8, IPGR2 6 for IEEE 802.3 (copper).
inline constexpr uint32_t kTipgCopper = 10 | (8u << 10) | (6u << 20);

inline constexpr uint32_t kRahAddressValid = 1u << 31;

// ---- Descriptors (3.2.3, 3.3.3: legacy formats) -----------------------------------------------

struct RxDescriptor {
    uint64_t m_address;
    uint16_t m_length;
    uint16_t m_checksum;
    uint8_t m_status;
    uint8_t m_errors;
    uint16_t m_special;
};
static_assert(sizeof(RxDescriptor) == 16, "a legacy receive descriptor is 16 bytes");

struct TxDescriptor {
    uint64_t m_address;
    uint16_t m_length;
    uint8_t m_cso;
    uint8_t m_command;
    uint8_t m_status;
    uint8_t m_css;
    uint16_t m_special;
};
static_assert(sizeof(TxDescriptor) == 16, "a legacy transmit descriptor is 16 bytes");

inline constexpr uint8_t kRxDone = 1u << 0;          // DD
inline constexpr uint8_t kRxEndOfPacket = 1u << 1;   // EOP
// CE, SE, SEQ, CXE, RXE: the frame is bad. TCPE and IPE need checksum offload.
inline constexpr uint8_t kRxFrameErrors = 0x01 | 0x02 | 0x04 | 0x10 | 0x80;

inline constexpr uint8_t kTxEndOfPacket = 1u << 0;   // EOP
inline constexpr uint8_t kTxInsertCrc = 1u << 1;     // IFCS
inline constexpr uint8_t kTxReportStatus = 1u << 3;  // RS
inline constexpr uint8_t kTxDone = 1u << 0;          // DD in the status byte

inline constexpr size_t kRxDescriptors = 64;  // a multiple of 8: the ring length is a multiple of 128 bytes
inline constexpr size_t kTxDescriptors = 32;
inline constexpr size_t kBufferBytes = 2048;
static_assert((kRxDescriptors * sizeof(RxDescriptor)) % 128 == 0 &&
                  (kTxDescriptors * sizeof(TxDescriptor)) % 128 == 0,
              "ring lengths are multiples of 128 bytes (13.4.29, 13.4.40)");

}  // namespace valk::drivers::e1000
