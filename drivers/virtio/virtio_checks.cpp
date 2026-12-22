// Compile-time checks of the VirtIO protocol logic (ROADMAP 11.2-11.4,
// include/drivers/virtio/virtio.hpp): device IDs, feature negotiation, the
// split-queue layout and the block request header. Nothing here runs.

#include <stddef.h>
#include <stdint.h>

#include "drivers/virtio/virtio.hpp"

namespace valk::drivers::virtio {

namespace {

// Device IDs (4.1.2): modern 0x1040 + type; transitional ones by subsystem.
static_assert(device_type(kDeviceBlockModern, 0) == kTypeBlock);
static_assert(device_type(kDeviceBlockTransitional, kTypeBlock) == kTypeBlock);
static_assert(device_type(0x1000, 1) == 1, "transitional network");
static_assert(device_type(0x1041, 0) == 1, "modern network");
static_assert(device_type(0x1100, 2) == 0, "not a virtio ID");
static_assert(device_type(0x0FFF, 2) == 0);

// Feature negotiation (3.1.1): only what both sides want, and nothing the
// driver requires may be missing.
constexpr Features kOffered = kFeatureVersion1 | kBlkFlush | kBlkSegMax | kBlkSizeMax |
                              kFeatureEventIdx | kFeatureIndirectDesc | kBlkMultiQueue;
static_assert(negotiate(kOffered, kBlkWanted | kTransportWanted, kTransportRequired).ok());
static_assert(negotiate(kOffered, kBlkWanted | kTransportWanted, kTransportRequired).m_accepted ==
              (kFeatureVersion1 | kBlkFlush | kBlkSegMax | kBlkSizeMax),
              "no event index, indirect descriptors or multiqueue: not wanted");
static_assert(!negotiate(kBlkFlush, kBlkWanted, kTransportRequired).ok(),
              "a legacy device without VERSION_1 is refused");
static_assert(negotiate(kBlkFlush, kBlkWanted, kTransportRequired).m_missing == kFeatureVersion1);
static_assert(negotiate(kFeatureVersion1 | kFeatureAccessPlatform, 0, kTransportRequired)
                  .m_accepted == kFeatureVersion1,
              "a feature not wanted is not accepted");
static_assert(negotiate(kFeatureVersion1 | kFeatureAccessPlatform, kTransportWanted,
                        kTransportRequired)
                  .m_accepted == (kFeatureVersion1 | kFeatureAccessPlatform));
static_assert(negotiate(0, 0, 0).ok() && negotiate(0, 0, 0).m_accepted == 0);
static_assert((kTransportWanted & kFeatureRingPacked) == 0, "the split ring only");
static_assert(feature(32) == (uint64_t{1} << 32) && kFeatureVersion1 == uint64_t{0x1'0000'0000});

// Queue sizes (2.7): powers of two up to 32768.
static_assert(valid_queue_size(1) && valid_queue_size(128) && valid_queue_size(32768));
static_assert(!valid_queue_size(0) && !valid_queue_size(3) && !valid_queue_size(65536));

// The split-queue layout (2.7): descriptors 16 bytes each, the available ring
// after them (2-byte aligned), the used ring 4-byte aligned after that.
static_assert(queue_layout(128).m_desc == 0);
static_assert(queue_layout(128).m_avail == 2048);
static_assert(queue_layout(128).m_used == 2312, "2048 + 4 + 256 + 2 = 2310, aligned to 4");
static_assert(queue_layout(128).m_bytes == 3342, "2312 + 4 + 1024 + 2");
static_assert(queue_layout(256).m_avail == 4096 && queue_layout(256).m_used == 4616);
static_assert(queue_layout(1).m_bytes == 16 + 8 + 4 + 8 + 2, "one entry");
static_assert(queue_layout(2).m_used % 4 == 0 && queue_layout(4).m_used % 4 == 0);
static_assert(queue_layout(64).m_bytes <= 4096 && queue_layout(128).m_bytes <= 4096 &&
              queue_layout(256).m_bytes > 4096);

// The block request header counts 512-byte units whatever the block size.
static_assert(blk_header_sector(7, 9) == 7);
static_assert(blk_header_sector(7, 12) == 56, "a 4096-byte sector is eight units");
static_assert(blk_header_sector(uint64_t{1} << 40, 12) == uint64_t{1} << 43);

// Common configuration fields (4.1.4.3): the offsets of the 1.0 layout.
static_assert(kCommonDeviceStatus == 0x14 && kCommonQueueSelect == 0x16 &&
              kCommonQueueNotifyOff == 0x1E && kCommonQueueDesc == 0x20 &&
              kCommonQueueDevice + 8 == kCommonSize);

static_assert(block_feature_name(32) == "VERSION_1" && block_feature_name(9) == "FLUSH" &&
              block_feature_name(3).empty());

}  // namespace

}  // namespace valk::drivers::virtio
