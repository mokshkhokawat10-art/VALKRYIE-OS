// RAM disks in the kernel heap (ROADMAP 9.1, storage/ram_disks.hpp).

#include "storage/ram_disks.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "drivers/block_device.hpp"
#include "drivers/ram_disk.hpp"
#include "lib/bytes.hpp"
#include "lib/span.hpp"
#include "memory/heap.hpp"
#include "storage/registry.hpp"

namespace valk::storage {

namespace {

namespace block = drivers::block;

struct Record {
    bool m_used = false;  // reserved, or holding a disk
    DeviceId m_id = kNoDevice;
    block::RamDisk* m_disk = nullptr;
};

constinit Record records[kMaxRamDisks];

Record* reserve_record() {
    const arch::InterruptGuard guard;
    for (Record& record : records) {
        if (!record.m_used) {
            record.m_used = true;
            return &record;
        }
    }
    return nullptr;
}

void release_record(Record& record) {
    const arch::InterruptGuard guard;
    record = Record{};
}

Record* find_record(DeviceId id) {
    const arch::InterruptGuard guard;
    for (Record& record : records) {
        if (record.m_used && record.m_disk != nullptr && record.m_id == id) {
            return &record;
        }
    }
    return nullptr;
}

}  // namespace

Status create_ram_disk(uint64_t bytes, uint32_t sector_size, DeviceId& id,
                       block::Status& device_status) {
    id = kNoDevice;
    device_status = block::Status::kOk;
    if (!block::is_valid_sector_size(sector_size) || bytes == 0 || bytes > kMaxRamDiskBytes ||
        (bytes & (sector_size - 1)) != 0) {
        return Status::kInvalidArgument;
    }
    Record* const record = reserve_record();
    if (record == nullptr) {
        return Status::kTooManyRamDisks;
    }

    // Page-aligned, so a disk's sectors never straddle more pages than needed.
    const size_t size = static_cast<size_t>(bytes);
    uint8_t* const memory = static_cast<uint8_t*>(heap::kmalloc(size, heap::kMaxAlignment));
    if (memory == nullptr) {
        release_record(*record);
        return Status::kNoMemory;
    }
    memset(memory, 0, size);
    block::RamDisk* const disk =
        heap::create<block::RamDisk>(lib::Span<uint8_t>{memory, size}, sector_size, false);
    if (disk == nullptr) {
        heap::kfree(memory);
        release_record(*record);
        return Status::kNoMemory;
    }
    if (const Status status = register_device(*disk, id, device_status); status != Status::kOk) {
        heap::destroy(disk);
        heap::kfree(memory);
        release_record(*record);
        return status;
    }
    {
        const arch::InterruptGuard guard;
        record->m_id = id;
        record->m_disk = disk;
    }
    return Status::kOk;
}

Status destroy_ram_disk(DeviceId id) {
    Record* const record = find_record(id);
    if (record == nullptr) {
        return Status::kNotFound;
    }
    if (const Status status = unregister_device(id); status != Status::kOk) {
        return status;
    }
    // Unregistered: nobody can open the disk any more.
    uint8_t* const memory = record->m_disk->storage().data();
    heap::destroy(record->m_disk);
    heap::kfree(memory);
    release_record(*record);
    return Status::kOk;
}

size_t ram_disk_count() {
    const arch::InterruptGuard guard;
    size_t count = 0;
    for (const Record& record : records) {
        if (record.m_used && record.m_disk != nullptr) {
            ++count;
        }
    }
    return count;
}

}  // namespace valk::storage
