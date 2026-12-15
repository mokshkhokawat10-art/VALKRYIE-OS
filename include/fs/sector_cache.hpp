#pragma once

// A bounded sector cache for disk file systems (ROADMAP 9.5,
// ARCHITECTURE.md §8). A file system owns one per mounted volume and puts
// its metadata through it: FAT32 its FAT and directory sectors. File data
// bypasses it in multi-sector transfers.
//
// - Bounded: kBytes of sector data (64 sectors of 512 bytes, 8 of 4096),
//   inside the owner's object; nothing is allocated.
// - Least recently used slot is replaced; a dirty one is stored first.
// - A sector is either written through (store now, keep it clean) or marked
//   dirty (stored by flush() or when replaced). The owner decides per
//   sector: FAT32 marks FAT sectors dirty and writes directory sectors
//   through.
// - A sector whose write-through fails is dropped (ROADMAP 9.6): the next get()
//   reads what the device holds, so the cache never shows a change that its
//   owner was told had failed.
// - Explicit invalidation: invalidate() drops a range the owner is about to
//   overwrite by other means (a data write), so no stale copy outlives it;
//   invalidate_all() stores and drops everything.
// - The owner's Backend reads and writes the device, through the storage
//   I/O manager (storage/io.hpp); the block layer below is unchanged.
//
// Not synchronized: the owner's lock (the VFS lock) covers it. A pointer
// from get() is valid until the next call into the cache.

#include <stddef.h>
#include <stdint.h>

#include "drivers/block_device.hpp"
#include "fs/node.hpp"
#include "lib/span.hpp"

namespace valk::fs {

class SectorCache {
public:
    // Where missing sectors come from and dirty ones go.
    class Backend {
    public:
        [[nodiscard]] virtual Status load_sector(uint64_t lba, lib::Span<uint8_t> out) = 0;
        [[nodiscard]] virtual Status store_sector(uint64_t lba,
                                                  lib::Span<const uint8_t> data) = 0;

    protected:
        constexpr Backend() = default;
        ~Backend() = default;
        Backend(const Backend&) = default;
        Backend& operator=(const Backend&) = default;
    };

    static constexpr size_t kBytes = 32 * 1024;
    static constexpr size_t kMaxSlots = kBytes / drivers::block::kMinSectorSize;

    struct Stats {
        uint64_t m_hits = 0;
        uint64_t m_misses = 0;
        uint64_t m_replaced = 0;        // valid slots given to another sector
        uint64_t m_stores = 0;          // sectors written: dirty ones and write-throughs
        uint64_t m_invalidated = 0;     // sectors dropped by invalidate()/invalidate_all()
        uint32_t m_slots = 0;
        uint32_t m_used = 0;
        uint32_t m_dirty = 0;
    };

    constexpr SectorCache() = default;
    SectorCache(const SectorCache&) = delete;
    SectorCache& operator=(const SectorCache&) = delete;

    // Empty, for sectors of `sector_size` bytes (a valid block sector size).
    void init(Backend& backend, uint32_t sector_size);

    // The cached sector `lba`, read on a miss: sector_size() bytes the caller
    // may change, then hand back with write_through() or mark_dirty().
    [[nodiscard]] Status get(uint64_t lba, uint8_t*& data);
    // Stores the sector now; it stays cached and clean, or is dropped if the
    // store fails. Precondition: cached.
    [[nodiscard]] Status write_through(uint64_t lba);
    // The sector is stored later. Precondition: cached.
    void mark_dirty(uint64_t lba);
    // Stores every dirty sector.
    [[nodiscard]] Status flush();
    // Drops the cached sectors in [first, first + count), which must not be dirty.
    void invalidate(uint64_t first, uint64_t count);
    // flush(), then drops everything.
    [[nodiscard]] Status invalidate_all();
    // Drops everything without storing it: for an owner that has stopped
    // writing (ROADMAP 9.6).
    void discard();

    [[nodiscard]] uint32_t sector_size() const { return m_sector_size; }
    [[nodiscard]] Stats stats() const;

private:
    struct Slot {
        uint64_t m_lba = 0;
        uint64_t m_used = 0;  // the clock at its last get()
        bool m_valid = false;
        bool m_dirty = false;
    };

    [[nodiscard]] Slot* find(uint64_t lba);
    [[nodiscard]] uint8_t* data_of(const Slot& slot);
    [[nodiscard]] Status store(Slot& slot);

    Backend* m_backend = nullptr;
    uint32_t m_sector_size = 0;
    uint32_t m_slot_count = 0;
    uint64_t m_clock = 0;
    Stats m_stats;
    Slot m_slots[kMaxSlots];
    alignas(64) uint8_t m_data[kBytes] = {};
};

}  // namespace valk::fs
