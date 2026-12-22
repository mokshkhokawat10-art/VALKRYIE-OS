#pragma once

// VirtIO 1.x over PCI (ROADMAP 11.2-11.5, ARCHITECTURE.md §7): the protocol
// facts, constexpr so that drivers/virtio/virtio_checks.cpp checks them at
// compile time. No hardware access here: the transport is pci_transport.hpp,
// the split virtqueue virtqueue.hpp, the block driver drivers/virtio_blk.hpp.
//
// Source: Virtual I/O Device (VIRTIO) Version 1.2, OASIS Committee
// Specification 01 (2022): 2.1 device status, 2.2 feature bits, 2.7 split
// virtqueues, 4.1 virtio over PCI, 5.2 the block device, 6 reserved features.
// Only the modern (1.x) interface is driven: a legacy-only (0.9.5) device has
// no common configuration structure and is refused.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"

namespace valk::drivers::virtio {

// ---- PCI identification (4.1.2) ----------------------------------------------------------

inline constexpr uint16_t kVendor = 0x1AF4;
// Transitional devices keep the legacy IDs 0x1000-0x103F (the subsystem ID is
// the device type); modern-only ones are 0x1040 + the device type.
inline constexpr uint16_t kTransitionalFirst = 0x1000;
inline constexpr uint16_t kTransitionalLast = 0x103F;
inline constexpr uint16_t kModernBase = 0x1040;
inline constexpr uint16_t kTypeBlock = 2;
inline constexpr uint16_t kDeviceBlockTransitional = 0x1001;
inline constexpr uint16_t kDeviceBlockModern = kModernBase + kTypeBlock;  // 0x1042

// The device type a PCI device ID stands for; 0 if it is not a virtio ID.
// `subsystem` is the subsystem ID, the type of a transitional device.
[[nodiscard]] constexpr uint16_t device_type(uint16_t device_id, uint16_t subsystem) {
    if (device_id >= kModernBase && device_id <= kModernBase + 0x3F) {
        return static_cast<uint16_t>(device_id - kModernBase);
    }
    if (device_id >= kTransitionalFirst && device_id <= kTransitionalLast) {
        return subsystem;
    }
    return 0;
}

// ---- Device status (2.1) ----------------------------------------------------------------

inline constexpr uint8_t kStatusAcknowledge = 1u << 0;
inline constexpr uint8_t kStatusDriver = 1u << 1;
inline constexpr uint8_t kStatusDriverOk = 1u << 2;
inline constexpr uint8_t kStatusFeaturesOk = 1u << 3;
inline constexpr uint8_t kStatusNeedsReset = 1u << 6;
inline constexpr uint8_t kStatusFailed = 1u << 7;

// ---- Feature bits (2.2, 6) --------------------------------------------------------------

using Features = uint64_t;

inline constexpr Features feature(uint32_t bit) {
    return Features{1} << bit;
}

// Transport and ring features (6).
inline constexpr Features kFeatureIndirectDesc = feature(28);
inline constexpr Features kFeatureEventIdx = feature(29);
inline constexpr Features kFeatureVersion1 = feature(32);
inline constexpr Features kFeatureAccessPlatform = feature(33);
inline constexpr Features kFeatureRingPacked = feature(34);
inline constexpr Features kFeatureInOrder = feature(35);
inline constexpr Features kFeatureOrderPlatform = feature(36);
inline constexpr Features kFeatureSrIov = feature(37);
inline constexpr Features kFeatureNotificationData = feature(38);

// The block device's (5.2.3).
inline constexpr Features kBlkSizeMax = feature(1);
inline constexpr Features kBlkSegMax = feature(2);
inline constexpr Features kBlkGeometry = feature(4);
inline constexpr Features kBlkReadOnly = feature(5);
inline constexpr Features kBlkBlockSize = feature(6);
inline constexpr Features kBlkFlush = feature(9);
inline constexpr Features kBlkTopology = feature(10);
inline constexpr Features kBlkConfigWce = feature(11);
inline constexpr Features kBlkMultiQueue = feature(12);
inline constexpr Features kBlkDiscard = feature(13);
inline constexpr Features kBlkWriteZeroes = feature(14);

// Feature negotiation (3.1.1, ROADMAP 11.3): the driver accepts what the device
// offers of what it can use, and the device must offer what it requires.
struct Negotiation {
    Features m_accepted = 0;  // written back to the device
    Features m_missing = 0;   // required, not offered

    [[nodiscard]] constexpr bool ok() const { return m_missing == 0; }
};

// `offered` by the device; `wanted` (used if offered) and `required` (refused
// without) by the driver. Nothing outside wanted | required is accepted.
[[nodiscard]] constexpr Negotiation negotiate(Features offered, Features wanted,
                                              Features required) {
    return Negotiation{offered & (wanted | required), required & ~offered};
}

// What this kernel's virtio drivers accept of the transport features: version
// 1 (required, the modern interface), and ACCESS_PLATFORM when offered: the
// device then uses bus addresses, which equal physical ones here (no IOMMU is
// set up: ARCHITECTURE.md §7). No packed ring, event index, indirect
// descriptors or notification data: the split ring and plain notifications.
inline constexpr Features kTransportRequired = kFeatureVersion1;
inline constexpr Features kTransportWanted = kFeatureAccessPlatform;

// The name of feature `bit` of a block device, for the log; empty if unknown.
[[nodiscard]] constexpr lib::StringView block_feature_name(uint32_t bit) {
    switch (bit) {
    case 1:
        return "SIZE_MAX";
    case 2:
        return "SEG_MAX";
    case 4:
        return "GEOMETRY";
    case 5:
        return "RO";
    case 6:
        return "BLK_SIZE";
    case 9:
        return "FLUSH";
    case 10:
        return "TOPOLOGY";
    case 11:
        return "CONFIG_WCE";
    case 12:
        return "MQ";
    case 13:
        return "DISCARD";
    case 14:
        return "WRITE_ZEROES";
    case 28:
        return "INDIRECT_DESC";
    case 29:
        return "EVENT_IDX";
    case 32:
        return "VERSION_1";
    case 33:
        return "ACCESS_PLATFORM";
    case 34:
        return "RING_PACKED";
    case 35:
        return "IN_ORDER";
    case 36:
        return "ORDER_PLATFORM";
    case 37:
        return "SR_IOV";
    case 38:
        return "NOTIFICATION_DATA";
    default:
        return {};
    }
}

// ---- Virtio structures in PCI capabilities (4.1.4) ----------------------------------------

// cfg_type of a vendor-specific (0x09) capability.
enum class CapType : uint8_t {
    kCommon = 1,
    kNotify = 2,
    kIsr = 3,
    kDevice = 4,
    kPciConfig = 5,
    kSharedMemory = 8,
    kVendorData = 9,
};

// struct virtio_pci_cap: offsets in configuration space from the capability.
inline constexpr uint16_t kCapLength = 2;  // cap_len
inline constexpr uint16_t kCapType = 3;    // cfg_type
inline constexpr uint16_t kCapBar = 4;
inline constexpr uint16_t kCapOffset = 8;
inline constexpr uint16_t kCapRegionLength = 12;
inline constexpr uint16_t kCapNotifyMultiplier = 16;  // virtio_pci_notify_cap only
inline constexpr uint8_t kCapMinLength = 16;
inline constexpr uint8_t kNotifyCapMinLength = 20;

// struct virtio_pci_common_cfg (4.1.4.3).
inline constexpr size_t kCommonDeviceFeatureSelect = 0x00;  // le32
inline constexpr size_t kCommonDeviceFeature = 0x04;        // le32, read-only
inline constexpr size_t kCommonDriverFeatureSelect = 0x08;  // le32
inline constexpr size_t kCommonDriverFeature = 0x0C;        // le32
inline constexpr size_t kCommonConfigMsixVector = 0x10;     // le16
inline constexpr size_t kCommonNumQueues = 0x12;            // le16, read-only
inline constexpr size_t kCommonDeviceStatus = 0x14;         // u8
inline constexpr size_t kCommonConfigGeneration = 0x15;     // u8, read-only
inline constexpr size_t kCommonQueueSelect = 0x16;          // le16
inline constexpr size_t kCommonQueueSize = 0x18;            // le16
inline constexpr size_t kCommonQueueMsixVector = 0x1A;      // le16
inline constexpr size_t kCommonQueueEnable = 0x1C;          // le16
inline constexpr size_t kCommonQueueNotifyOff = 0x1E;       // le16, read-only
inline constexpr size_t kCommonQueueDesc = 0x20;            // le64
inline constexpr size_t kCommonQueueDriver = 0x28;          // le64: the available ring
inline constexpr size_t kCommonQueueDevice = 0x30;          // le64: the used ring
inline constexpr size_t kCommonSize = 0x38;

// No MSI-X vector: the event raises no interrupt (with MSI-X on).
inline constexpr uint16_t kNoVector = 0xFFFF;

// The ISR status byte (4.1.4.5), cleared by reading it: INTx only.
inline constexpr uint8_t kIsrQueue = 1u << 0;
inline constexpr uint8_t kIsrConfig = 1u << 1;

// ---- Split virtqueues (2.7) -------------------------------------------------------------

inline constexpr uint16_t kDescNext = 1;
inline constexpr uint16_t kDescWrite = 2;  // the device writes the buffer
inline constexpr uint16_t kDescIndirect = 4;

inline constexpr size_t kDescriptorSize = 16;
inline constexpr size_t kUsedElementSize = 8;
inline constexpr uint32_t kMaxQueueSize = 32768;

// A split queue's size is a power of two from 1 to 32768 (2.7).
[[nodiscard]] constexpr bool valid_queue_size(uint32_t size) {
    return size != 0 && size <= kMaxQueueSize && (size & (size - 1)) == 0;
}

// Where the three parts of a split queue of `size` entries lie in one block of
// memory, and how long it is: the descriptor table (16-byte aligned), the
// available ring (flags, idx, ring[size], used_event; 2-byte aligned), the used
// ring (flags, idx, ring[size] of 8 bytes, avail_event; 4-byte aligned).
struct QueueLayout {
    size_t m_desc = 0;
    size_t m_avail = 0;
    size_t m_used = 0;
    size_t m_bytes = 0;
};

[[nodiscard]] constexpr QueueLayout queue_layout(uint32_t size) {
    QueueLayout layout;
    layout.m_desc = 0;
    layout.m_avail = kDescriptorSize * size;
    const size_t avail_end = layout.m_avail + 4 + 2 * size_t{size} + 2;
    layout.m_used = (avail_end + 3) & ~size_t{3};
    layout.m_bytes = layout.m_used + 4 + kUsedElementSize * size + 2;
    return layout;
}

// ---- The block device (5.2) -------------------------------------------------------------

// struct virtio_blk_config, in the device-specific structure.
inline constexpr size_t kBlkConfigCapacity = 0x00;  // le64, in 512-byte sectors
inline constexpr size_t kBlkConfigSizeMax = 0x08;   // le32, with SIZE_MAX
inline constexpr size_t kBlkConfigSegMax = 0x0C;    // le32, with SEG_MAX
inline constexpr size_t kBlkConfigBlockSize = 0x14;  // le32, with BLK_SIZE
inline constexpr size_t kBlkConfigMinSize = 0x18;

// Requests: a 16-byte header (type, reserved, sector), the data, a status byte.
inline constexpr uint32_t kBlkTypeIn = 0;
inline constexpr uint32_t kBlkTypeOut = 1;
inline constexpr uint32_t kBlkTypeFlush = 4;
inline constexpr uint32_t kBlkTypeGetId = 8;
inline constexpr uint8_t kBlkStatusOk = 0;
inline constexpr uint8_t kBlkStatusIoError = 1;
inline constexpr uint8_t kBlkStatusUnsupported = 2;
inline constexpr size_t kBlkHeaderBytes = 16;
inline constexpr size_t kBlkIdBytes = 20;  // GET_ID: the serial, NUL-padded
// The header's sector and the capacity count 512-byte units, whatever BLK_SIZE says.
inline constexpr uint32_t kBlkSectorShift = 9;

// What the block driver accepts of the block features: read-only, the
// device's logical block size, a flush command, and the limits on a request.
inline constexpr Features kBlkWanted =
    kBlkReadOnly | kBlkBlockSize | kBlkFlush | kBlkSizeMax | kBlkSegMax;

// The header's sector field for a request at logical sector `lba` of a disk
// with sectors of 2^shift bytes.
[[nodiscard]] constexpr uint64_t blk_header_sector(uint64_t lba, uint32_t shift) {
    return lba << (shift - kBlkSectorShift);
}

}  // namespace valk::drivers::virtio
