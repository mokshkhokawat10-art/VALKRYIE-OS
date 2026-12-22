// Partitions as block devices (ROADMAP 9.3, drivers/partition.hpp).

#include "drivers/partition.hpp"

#include <stddef.h>
#include <stdint.h>

#include "core/assert.hpp"
#include "drivers/block_device.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::drivers::block {

void Partition::attach(BlockDevice& parent, uint64_t start, uint64_t count, bool read_only,
                       lib::StringView model) {
    VALK_ASSERT(!initialized(), "partition: attach() after init()");
    VALK_ASSERT(&parent != this, "partition: its own parent");
    m_parent = &parent;
    m_start = start;
    m_count = count;
    m_read_only = read_only;
    m_model = model;
}

Status Partition::do_init(Info& info) {
    if (m_parent == nullptr || !m_parent->initialized()) {
        return Status::kNotPresent;
    }
    // The window must lie in the parent (overflow-safe).
    const uint64_t parent_sectors = m_parent->sector_count();
    if (m_count == 0 || m_start >= parent_sectors || m_count > parent_sectors - m_start) {
        return Status::kBadGeometry;
    }
    info.m_kind = Kind::kPartition;
    info.m_model = m_model;
    info.m_geometry =
        Geometry{.m_sector_size = m_parent->sector_size(), .m_sector_count = m_count};
    // How the parent transfers (DMA, interrupts: ROADMAP 11) is the partition's too.
    constexpr Capabilities kInherited = kCapabilityRead | kCapabilityWrite | kCapabilityFlush |
                                        kCapabilityRemovable | kCapabilityDma |
                                        kCapabilityInterrupts;
    Capabilities capabilities = m_parent->capabilities() & kInherited;
    if (m_read_only) {
        capabilities &= ~kCapabilityWrite;
    }
    info.m_capabilities = capabilities;
    return Status::kOk;
}

Status Partition::do_read(uint64_t lba, uint32_t count, lib::Span<uint8_t> buffer) {
    // The block layer checked the request against the window; once more here,
    // before the offset is added.
    if (lba >= m_count || count > m_count - lba) {
        return Status::kOutOfRange;
    }
    return m_parent->read(m_start + lba, count, buffer);
}

Status Partition::do_write(uint64_t lba, uint32_t count, lib::Span<const uint8_t> data) {
    VALK_ASSERT(!m_read_only, "partition: write to a read-only partition not refused");
    if (lba >= m_count || count > m_count - lba) {
        return Status::kOutOfRange;
    }
    return m_parent->write(m_start + lba, count, data);
}

Status Partition::do_flush() {
    return m_parent->flush();
}

bool Partition::do_present() const {
    return m_parent != nullptr && m_parent->available();
}

}  // namespace valk::drivers::block
