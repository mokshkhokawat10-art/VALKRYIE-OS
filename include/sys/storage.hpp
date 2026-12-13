#pragma once

// Block device services (ROADMAP 9.2, ARCHITECTURE.md §9): what the shell may
// see of the block device registry (§7): the list of devices and reads of
// single sectors. Nothing writes to a device through this API.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "sys/types.hpp"

namespace valk::sys {

inline constexpr size_t kMaxBlockDeviceName = 15;
inline constexpr size_t kMaxBlockKind = 23;
inline constexpr size_t kMaxBlockModel = 40;

struct BlockDeviceInfo {
    uint32_t m_id = 0;
    char m_name[kMaxBlockDeviceName + 1] = {};  // "ata0", "ram0"
    char m_kind[kMaxBlockKind + 1] = {};        // "ATA/IDE (PIO)", "RAM disk"
    char m_model[kMaxBlockModel + 1] = {};
    uint32_t m_sector_size = 0;
    uint64_t m_sector_count = 0;
    bool m_read_only = false;
    bool m_flush = false;  // a write cache that a flush empties
    uint64_t m_reads = 0;  // requests served since the device came up
    uint64_t m_writes = 0;
    uint64_t m_refused = 0;
    uint64_t m_errors = 0;
};

// The registered block devices, and device `index` of them in id order.
// kNotFound past the last; kNotReady before the registry exists.
[[nodiscard]] size_t block_device_count();
[[nodiscard]] Status block_device_info(size_t index, BlockDeviceInfo& out);

// Copies the first out.size() bytes of sector `lba` of the device named
// `name` into `out`, and its sector size into `sector_size`. kNotFound (no
// such device), kInvalidArgument (`lba` past the end, or `out` longer than a
// sector), kIoError (the device failed), kNoMemory, kNotReady.
[[nodiscard]] Status read_block(lib::StringView name, uint64_t lba, lib::Span<uint8_t> out,
                                uint32_t& sector_size);

}  // namespace valk::sys
