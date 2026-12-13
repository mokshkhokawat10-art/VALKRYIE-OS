#pragma once

// RAM disks in the kernel heap (ROADMAP 9.1, ARCHITECTURE.md §7): core's owner
// of the RAM disk backend (drivers/ram_disk.hpp). create_ram_disk() allocates
// a disk's storage and its RamDisk object, zero-fills the storage and
// registers the disk; destroy_ram_disk() unregisters it and frees both. All
// allocation happens here, never in a disk's I/O path.
//
// A RAM disk over memory that already exists (a disk image, say) needs no
// factory: construct a drivers::block::RamDisk over it and register it.

#include <stddef.h>
#include <stdint.h>

#include "drivers/block_device.hpp"
#include "storage/registry.hpp"

namespace valk::storage {

inline constexpr size_t kMaxRamDisks = 4;
// The largest RAM disk: 16 MiB of the 256 MiB heap (memory/layout.hpp).
inline constexpr uint64_t kMaxRamDiskBytes = uint64_t{16} << 20;

// A zero-filled, writable RAM disk of `bytes` (a whole number of
// `sector_size` sectors, at most kMaxRamDiskBytes), registered; its id in
// `id`. kInvalidArgument, kTooManyRamDisks, kNoMemory, or a registration
// failure (register_device(), whose device status lands in `device_status`).
// On failure nothing stays allocated.
[[nodiscard]] Status create_ram_disk(uint64_t bytes, uint32_t sector_size, DeviceId& id,
                                     drivers::block::Status& device_status);

// Unregisters a disk create_ram_disk() made and frees its memory. kNotFound
// for any other id, kBusy while the disk is open.
[[nodiscard]] Status destroy_ram_disk(DeviceId id);

// The disks create_ram_disk() made that exist now.
[[nodiscard]] size_t ram_disk_count();

}  // namespace valk::storage
