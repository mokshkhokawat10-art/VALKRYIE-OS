// The block device services of include/sys/storage.hpp (ROADMAP 9.2): the
// registry's devices and single-sector reads, copied out as plain data.

#include <stddef.h>
#include <stdint.h>

#include "drivers/block_device.hpp"
#include "lib/bytes.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "memory/heap.hpp"
#include "storage/registry.hpp"
#include "sys/storage.hpp"
#include "sys/types.hpp"

namespace valk::sys {

namespace block = drivers::block;

size_t block_device_count() {
    return storage::ready() ? storage::device_count() : 0;
}

Status block_device_info(size_t index, BlockDeviceInfo& out) {
    if (!storage::ready()) {
        return Status::kNotReady;
    }
    storage::DeviceEntry entry;
    if (!storage::device_at(index, entry)) {
        return Status::kNotFound;
    }
    // The entry's device stays valid while it is open.
    block::BlockDevice* device = nullptr;
    if (storage::open(entry.m_id, device) != storage::Status::kOk) {
        return Status::kNotFound;
    }
    out = BlockDeviceInfo{};
    out.m_id = entry.m_id;
    copy_string(entry.m_name.view(), out.m_name);
    copy_string(block::kind_name(device->info().m_kind), out.m_kind);
    copy_string(device->info().m_model, out.m_model);
    out.m_sector_size = device->sector_size();
    out.m_sector_count = device->sector_count();
    out.m_read_only = device->read_only();
    out.m_flush = device->has(block::kCapabilityFlush);
    const block::Stats stats = device->stats();
    out.m_reads = stats.m_reads;
    out.m_writes = stats.m_writes;
    out.m_refused = stats.m_refused;
    out.m_errors = stats.m_errors;
    storage::close(entry.m_id);
    return Status::kOk;
}

Status read_block(lib::StringView name, uint64_t lba, lib::Span<uint8_t> out,
                  uint32_t& sector_size) {
    if (!storage::ready()) {
        return Status::kNotReady;
    }
    storage::DeviceEntry entry;
    block::BlockDevice* device = nullptr;
    if (storage::lookup(name, entry) != storage::Status::kOk ||
        storage::open(entry.m_id, device) != storage::Status::kOk) {
        return Status::kNotFound;
    }
    sector_size = device->sector_size();
    Status result = Status::kOk;
    if (lba >= device->sector_count() || out.size() > sector_size) {
        result = Status::kInvalidArgument;
    } else if (void* memory = heap::kmalloc(sector_size, 16); memory == nullptr) {
        result = Status::kNoMemory;
    } else {
        // A whole sector into a kernel buffer, then the part the caller asked for.
        const lib::Span<uint8_t> sector{static_cast<uint8_t*>(memory), sector_size};
        const block::Status status = device->read(lba, 1, sector);
        if (status == block::Status::kOk) {
            memcpy(out.data(), sector.data(), out.size());
        } else {
            result = Status::kIoError;
        }
        heap::kfree(memory);
    }
    storage::close(entry.m_id);
    return result;
}

}  // namespace valk::sys
