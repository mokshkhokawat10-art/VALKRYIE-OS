// Volumes: the file systems' view of a block device (ROADMAP 9.1, fs/volume.hpp).

#include "fs/volume.hpp"

#include <stddef.h>
#include <stdint.h>

#include "core/assert.hpp"
#include "drivers/block_device.hpp"
#include "lib/bytes.hpp"
#include "lib/span.hpp"
#include "storage/registry.hpp"

namespace valk::fs {

namespace block = drivers::block;

storage::Status Volume::open(storage::DeviceId id) {
    VALK_ASSERT(!is_open(), "volume: open() on an open volume");
    block::BlockDevice* device = nullptr;
    if (const storage::Status status = storage::open(id, device);
        status != storage::Status::kOk) {
        return status;
    }
    m_device = device;
    m_id = id;
    return storage::Status::kOk;
}

void Volume::close() {
    if (m_device == nullptr) {
        return;
    }
    storage::close(m_id);
    m_device = nullptr;
    m_id = storage::kNoDevice;
}

uint32_t Volume::sector_size() const {
    VALK_ASSERT(is_open(), "volume: not open");
    return m_device->sector_size();
}

uint64_t Volume::sector_count() const {
    VALK_ASSERT(is_open(), "volume: not open");
    return m_device->sector_count();
}

uint64_t Volume::size_bytes() const {
    return sector_count() << block::sector_shift(sector_size());
}

bool Volume::read_only() const {
    VALK_ASSERT(is_open(), "volume: not open");
    return m_device->read_only();
}

block::Status Volume::read_sectors(uint64_t lba, uint32_t count, lib::Span<uint8_t> buffer) {
    VALK_ASSERT(is_open(), "volume: not open");
    return m_device->read(lba, count, buffer);
}

block::Status Volume::write_sectors(uint64_t lba, uint32_t count,
                                    lib::Span<const uint8_t> data) {
    VALK_ASSERT(is_open(), "volume: not open");
    return m_device->write(lba, count, data);
}

block::Status Volume::flush() {
    VALK_ASSERT(is_open(), "volume: not open");
    return m_device->flush();
}

block::Status Volume::check_bytes(uint64_t offset, size_t size,
                                  lib::Span<uint8_t> scratch) const {
    if (scratch.size() != sector_size()) {
        return block::Status::kBadBufferSize;
    }
    const uint64_t total = size_bytes();
    if (offset > total || size > total - offset) {
        return block::Status::kOutOfRange;
    }
    return block::Status::kOk;
}

block::Status Volume::read_bytes(uint64_t offset, lib::Span<uint8_t> out,
                                 lib::Span<uint8_t> scratch) {
    VALK_ASSERT(is_open(), "volume: not open");
    if (const block::Status status = check_bytes(offset, out.size(), scratch);
        status != block::Status::kOk) {
        return status;
    }
    const uint32_t size = sector_size();
    const uint32_t shift = block::sector_shift(size);
    size_t done = 0;
    while (done < out.size()) {
        const uint64_t position = offset + done;
        const uint64_t lba = position >> shift;
        const size_t within = static_cast<size_t>(position & (size - 1));
        const size_t left = out.size() - done;
        if (within == 0 && left >= size) {
            // Whole sectors go straight into `out`, up to one request's worth.
            uint64_t sectors = left >> shift;
            if (sectors > block::kMaxRequestSectors) {
                sectors = block::kMaxRequestSectors;
            }
            const size_t bytes = static_cast<size_t>(sectors << shift);
            if (const block::Status status = m_device->read(
                    lba, static_cast<uint32_t>(sectors), out.subspan(done, bytes));
                status != block::Status::kOk) {
                return status;
            }
            done += bytes;
        } else {
            // A partial sector: through the scratch sector.
            if (const block::Status status = m_device->read(lba, 1, scratch);
                status != block::Status::kOk) {
                return status;
            }
            const size_t piece = size - within < left ? size - within : left;
            memcpy(out.data() + done, scratch.data() + within, piece);
            done += piece;
        }
    }
    return block::Status::kOk;
}

block::Status Volume::write_bytes(uint64_t offset, lib::Span<const uint8_t> data,
                                  lib::Span<uint8_t> scratch) {
    VALK_ASSERT(is_open(), "volume: not open");
    if (m_device->read_only()) {
        return block::Status::kReadOnly;
    }
    if (const block::Status status = check_bytes(offset, data.size(), scratch);
        status != block::Status::kOk) {
        return status;
    }
    const uint32_t size = sector_size();
    const uint32_t shift = block::sector_shift(size);
    size_t done = 0;
    while (done < data.size()) {
        const uint64_t position = offset + done;
        const uint64_t lba = position >> shift;
        const size_t within = static_cast<size_t>(position & (size - 1));
        const size_t left = data.size() - done;
        if (within == 0 && left >= size) {
            uint64_t sectors = left >> shift;
            if (sectors > block::kMaxRequestSectors) {
                sectors = block::kMaxRequestSectors;
            }
            const size_t bytes = static_cast<size_t>(sectors << shift);
            if (const block::Status status = m_device->write(
                    lba, static_cast<uint32_t>(sectors), data.subspan(done, bytes));
                status != block::Status::kOk) {
                return status;
            }
            done += bytes;
        } else {
            // A partial sector: read it, change the covered bytes, write it back.
            if (const block::Status status = m_device->read(lba, 1, scratch);
                status != block::Status::kOk) {
                return status;
            }
            const size_t piece = size - within < left ? size - within : left;
            memcpy(scratch.data() + within, data.data() + done, piece);
            if (const block::Status status =
                    m_device->write(lba, 1, lib::Span<const uint8_t>{scratch.data(), size});
                status != block::Status::kOk) {
                return status;
            }
            done += piece;
        }
    }
    return block::Status::kOk;
}

}  // namespace valk::fs
