// The RAM disk (ROADMAP 9.1, drivers/ram_disk.hpp).

#include "drivers/ram_disk.hpp"

#include <stddef.h>
#include <stdint.h>

#include "core/assert.hpp"
#include "lib/bytes.hpp"
#include "lib/span.hpp"
#include "memory/layout.hpp"

namespace valk::drivers::block {

Status RamDisk::do_init(Info& info) {
    if (!is_valid_sector_size(m_sector_size)) {
        return Status::kBadGeometry;
    }
    const uint64_t bytes = m_storage.size();
    const uint64_t count = bytes >> sector_shift(m_sector_size);
    // At least one sector, and no partial sector at the end.
    if (count == 0 || (bytes & (m_sector_size - 1)) != 0) {
        return Status::kBadGeometry;
    }
    if (m_storage.data() == nullptr ||
        !mm::is_kernel_range(reinterpret_cast<uintptr_t>(m_storage.data()), bytes)) {
        return Status::kBadBuffer;
    }
    info.m_kind = Kind::kRam;
    info.m_model = kModel;
    info.m_geometry = Geometry{.m_sector_size = m_sector_size, .m_sector_count = count};
    info.m_capabilities = kCapabilityRead | (m_read_only ? 0 : kCapabilityWrite);
    return Status::kOk;
}

lib::Span<uint8_t> RamDisk::sectors(uint64_t lba, uint32_t count) const {
    const uint32_t shift = sector_shift(m_sector_size);
    // The interface checked lba + count against the geometry, which init()
    // derived from the storage's size, so both fit a size_t.
    const size_t offset = static_cast<size_t>(lba << shift);
    const size_t bytes = static_cast<size_t>(uint64_t{count} << shift);
    const lib::Span<uint8_t> range = m_storage.subspan(offset, bytes);
    VALK_ASSERT(range.size() == bytes, "ram disk: request outside the storage");
    return range;
}

Status RamDisk::do_read(uint64_t lba, uint32_t count, lib::Span<uint8_t> buffer) {
    const lib::Span<uint8_t> source = sectors(lba, count);
    VALK_ASSERT(buffer.size() == source.size(), "ram disk: buffer size not checked");
    memcpy(buffer.data(), source.data(), source.size());
    return Status::kOk;
}

Status RamDisk::do_write(uint64_t lba, uint32_t count, lib::Span<const uint8_t> data) {
    VALK_ASSERT(!m_read_only, "ram disk: write to a read-only disk not refused");
    const lib::Span<uint8_t> target = sectors(lba, count);
    VALK_ASSERT(data.size() == target.size(), "ram disk: buffer size not checked");
    memcpy(target.data(), data.data(), target.size());
    return Status::kOk;
}

bool RamDisk::do_accepts_buffer(uintptr_t start, size_t size) const {
    const uintptr_t storage = reinterpret_cast<uintptr_t>(m_storage.data());
    // Both ranges are in the kernel half and do not wrap (checked), so the
    // ends do not overflow.
    const bool overlaps = start < storage + m_storage.size() && storage < start + size;
    return !overlaps;
}

}  // namespace valk::drivers::block
