// The FAT32 volume (ROADMAP 9.4, fs/fat32.hpp): probing and mounting, sector
// I/O through the storage I/O manager, the FAT and its clusters, and
// directory slots. Files and directories as fs::Node are in node.cpp.

#include <stddef.h>
#include <stdint.h>

#include "core/assert.hpp"
#include "core/log.hpp"
#include "drivers/block_device.hpp"
#include "drivers/rtc.hpp"
#include "fat32_internal.hpp"
#include "fs/fat32.hpp"
#include "fs/fat32_format.hpp"
#include "lib/bytes.hpp"
#include "lib/span.hpp"
#include "memory/heap.hpp"
#include "storage/io.hpp"
#include "storage/registry.hpp"

namespace valk::fs::fat32 {

namespace io = storage::io;
namespace block = drivers::block;

namespace detail {

namespace {

// The mounted volumes: which device each one holds, and whether a
// FileSystem pointer is one of them.
constinit Volume* volumes[kMaxVolumes] = {};

[[nodiscard]] bool register_volume(Volume* volume) {
    for (Volume*& slot : volumes) {
        if (slot == nullptr) {
            slot = volume;
            return true;
        }
    }
    return false;
}

void unregister_volume(const Volume* volume) {
    for (Volume*& slot : volumes) {
        if (slot == volume) {
            slot = nullptr;
        }
    }
}

[[nodiscard]] Volume* volume_on(storage::DeviceId id) {
    for (Volume* const volume : volumes) {
        if (volume != nullptr && volume->m_device == id) {
            return volume;
        }
    }
    return nullptr;
}

[[nodiscard]] uint32_t min_u32(uint32_t a, uint32_t b) {
    return a < b ? a : b;
}

}  // namespace

bool is_mounted_volume(const FileSystem* fs) {
    if (fs == nullptr) {
        return false;
    }
    for (const Volume* const volume : volumes) {
        if (volume != nullptr && static_cast<const FileSystem*>(volume) == fs) {
            return true;
        }
    }
    return false;
}

Volume::Volume(storage::DeviceId id, const BootSector& boot, bool read_only)
    : m_device(id), m_boot(boot), m_read_only(read_only) {}

// ---- Errors -----------------------------------------------------------------------------

Status Volume::corrupt(lib::StringView what, uint32_t cluster, Link link) {
    ++m_stats.m_corrupt;
    log::warn("fat32: %s: corrupt: %s (cluster %u: %s)", m_device_name.view(), what, cluster,
              link_name(link));
    return Status::kCorrupt;
}

Status Volume::io_failed(const io::Result& result, lib::StringView what) {
    switch (result.m_status) {
    case io::Status::kOk:
        return Status::kOk;
    case io::Status::kReadOnly:
        return Status::kReadOnly;
    case io::Status::kLockTimeout:
        log::warn("fat32: %s: %s: the disk stayed busy", m_device_name.view(), what);
        return Status::kBusy;
    default:
        break;
    }
    ++m_stats.m_io_errors;
    log::warn("fat32: %s: %s failed: %s (device: %s), sector %u", m_device_name.view(), what,
              io::status_name(result.m_status), block::status_name(result.m_device),
              result.m_lba);
    return Status::kIoError;
}

// ---- Sector I/O -------------------------------------------------------------------------

Status Volume::read_sectors(uint64_t lba, uint32_t count, lib::Span<uint8_t> out) {
    if (count == 0 || lba >= m_boot.m_total_sectors || count > m_boot.m_total_sectors - lba) {
        ++m_stats.m_corrupt;
        log::warn("fat32: %s: read of sectors %u+%u outside the volume refused",
                  m_device_name.view(), lba, count);
        return Status::kCorrupt;
    }
    const io::Result result = io::read_sectors(m_device, lba, count, out);
    if (!result.ok()) {
        return io_failed(result, "read");
    }
    m_stats.m_sectors_read += count;
    return Status::kOk;
}

Status Volume::raw_write(uint64_t lba, uint32_t count, lib::Span<const uint8_t> data) {
    if (m_read_only) {
        return Status::kReadOnly;
    }
    if (count == 0 || lba >= m_boot.m_total_sectors || count > m_boot.m_total_sectors - lba) {
        ++m_stats.m_corrupt;
        log::warn("fat32: %s: write of sectors %u+%u outside the volume refused",
                  m_device_name.view(), lba, count);
        return Status::kCorrupt;
    }
    const io::Result result = io::write_sectors(m_device, lba, count, data);
    if (!result.ok()) {
        return io_failed(result, "write");
    }
    m_stats.m_sectors_written += count;
    return Status::kOk;
}

Status Volume::write_data(uint64_t lba, uint32_t count, lib::Span<const uint8_t> data) {
    // Explicit invalidation: a directory sector cached from a cluster that
    // now holds file data (or a new, zeroed directory) must not be served.
    m_cache.invalidate(lba, count);
    return raw_write(lba, count, data);
}

Status Volume::zero_cluster(uint32_t cluster) {
    lib::fill_bytes(m_transfer, 0, sizeof(m_transfer));
    const uint32_t shift = m_boot.m_sector_shift;
    const uint32_t per_call = static_cast<uint32_t>(kTransferBytes >> shift);
    const uint64_t first = cluster_sector(m_boot, cluster);
    for (uint32_t done = 0; done < m_boot.m_sectors_per_cluster;) {
        const uint32_t count = min_u32(per_call, m_boot.m_sectors_per_cluster - done);
        const lib::Span<const uint8_t> zeros{m_transfer, size_t{count} << shift};
        if (const Status status = write_data(first + done, count, zeros);
            status != Status::kOk) {
            return status;
        }
        done += count;
    }
    return Status::kOk;
}

// ---- The FAT ------------------------------------------------------------------------------

uint64_t Volume::fat_lba(uint32_t sector) const {
    VALK_ASSERT(sector < m_boot.m_fat_sectors, "fat32: FAT sector past the FAT");
    return uint64_t{m_boot.m_first_fat_sector} +
           uint64_t{m_boot.m_active_fat} * m_boot.m_fat_sectors + sector;
}

Status Volume::load_sector(uint64_t lba, lib::Span<uint8_t> out) {
    return read_sectors(lba, 1, out);
}

Status Volume::store_sector(uint64_t lba, lib::Span<const uint8_t> data) {
    const uint64_t active = fat_lba(0);
    if (lba < active || lba - active >= m_boot.m_fat_sectors) {
        return raw_write(lba, 1, data);  // a directory sector
    }
    // A FAT sector: every copy when mirrored, the first one first;
    // otherwise the active one only.
    const uint64_t index = lba - active;
    for (uint32_t copy = 0; copy < m_boot.m_fat_count; ++copy) {
        if (!m_boot.m_mirrored && copy != m_boot.m_active_fat) {
            continue;
        }
        const uint64_t target =
            uint64_t{m_boot.m_first_fat_sector} + uint64_t{copy} * m_boot.m_fat_sectors + index;
        if (const Status status = raw_write(target, 1, data); status != Status::kOk) {
            return status;
        }
        ++m_stats.m_fat_sectors_written;
    }
    return Status::kOk;
}

Status Volume::fat_entry(uint32_t cluster, uint32_t& value) {
    VALK_ASSERT(cluster < m_boot.m_cluster_count + kFirstDataCluster,
                "fat32: FAT entry past the volume");
    const FatPosition position = fat_position(m_boot, cluster);
    uint8_t* sector = nullptr;
    if (const Status status = m_cache.get(fat_lba(position.m_sector), sector);
        status != Status::kOk) {
        return status;
    }
    value = load32(lib::Span<const uint8_t>{sector, m_boot.m_bytes_per_sector}, position.m_offset) &
            kEntryMask;
    return Status::kOk;
}

Status Volume::set_fat_entry(uint32_t cluster, uint32_t value) {
    VALK_ASSERT(is_data_cluster(cluster, m_boot.m_cluster_count),
                "fat32: FAT write for a cluster that does not exist");
    const FatPosition position = fat_position(m_boot, cluster);
    const uint64_t lba = fat_lba(position.m_sector);
    uint8_t* data = nullptr;
    if (const Status status = m_cache.get(lba, data); status != Status::kOk) {
        return status;
    }
    const lib::Span<uint8_t> sector{data, m_boot.m_bytes_per_sector};
    // The top four bits are reserved: kept as they are.
    const uint32_t kept =
        load32(lib::Span<const uint8_t>{sector.data(), sector.size()}, position.m_offset) &
        ~kEntryMask;
    store32(sector, position.m_offset, kept | (value & kEntryMask));
    m_cache.mark_dirty(lba);  // stored to every copy by commit() or replacement
    return Status::kOk;
}

Status Volume::next_link(uint32_t cluster, uint32_t& next, Link& link) {
    if (const Status status = fat_entry(cluster, next); status != Status::kOk) {
        return status;
    }
    link = classify(next, m_boot.m_cluster_count);
    return Status::kOk;
}

uint32_t Volume::max_directory_clusters() const {
    const uint64_t bytes = uint64_t{kMaxDirectoryEntries} * kEntryBytes;
    uint64_t clusters = bytes >> m_boot.m_cluster_shift;
    if (clusters == 0) {
        clusters = 1;
    }
    return clusters < m_boot.m_cluster_count ? static_cast<uint32_t>(clusters)
                                             : m_boot.m_cluster_count;
}

Status Volume::walk_chain(uint32_t first, uint32_t expected, uint32_t limit, ChainInfo& out) {
    out = ChainInfo{};
    out.m_first_cluster = first;
    const uint32_t bound = expected != 0 ? expected : limit;
    if (first == kNoCluster) {
        if (bound == 0) {
            return Status::kOk;  // an empty file has no chain
        }
        out.m_fault = Link::kFree;
        return corrupt(expected != 0 ? lib::StringView{"file with data but no cluster"}
                                     : lib::StringView{"directory without a cluster"},
                       first, Link::kFree);
    }
    if (!is_data_cluster(first, m_boot.m_cluster_count)) {
        out.m_fault = classify(first, m_boot.m_cluster_count);
        return corrupt("first cluster invalid", first, out.m_fault);
    }
    if (bound == 0) {
        out.m_fault = Link::kNext;
        return corrupt("empty file with a cluster chain", first, Link::kNext);
    }
    uint32_t cluster = first;
    for (uint32_t count = 1;; ++count) {
        out.m_clusters = count;
        out.m_last_cluster = cluster;
        uint32_t next = 0;
        Link link = Link::kEnd;
        if (const Status status = next_link(cluster, next, link); status != Status::kOk) {
            return status;
        }
        if (link == Link::kEnd) {
            if (expected != 0 && count != expected) {
                out.m_fault = Link::kEnd;
                return corrupt("chain shorter than its file", cluster, Link::kEnd);
            }
            out.m_fault = Link::kEnd;
            return Status::kOk;
        }
        if (link != Link::kNext) {
            out.m_fault = link;
            return corrupt("broken cluster chain", cluster, link);
        }
        if (count == bound) {
            // A file's chain must end after its last cluster, a directory's
            // within the directory size limit: a loop never ends.
            out.m_fault = Link::kNext;
            return corrupt(expected != 0 ? lib::StringView{"chain longer than its file, or a loop"}
                                         : lib::StringView{"directory chain too long, or a loop"},
                           cluster, Link::kNext);
        }
        cluster = next;
    }
}

Status Volume::allocate_chain(uint32_t previous, uint32_t count, bool zero, uint32_t& first,
                              uint32_t& last) {
    first = kNoCluster;
    last = kNoCluster;
    if (count == 0) {
        return Status::kOk;
    }
    if (m_read_only) {
        return Status::kReadOnly;
    }
    if (count > m_free_clusters) {
        return Status::kNoSpace;
    }
    uint32_t head = kNoCluster;
    uint32_t tail = kNoCluster;
    uint32_t allocated = 0;
    uint32_t candidate = m_next_free;
    uint32_t searched = 0;
    Status status = Status::kOk;
    while (allocated < count && status == Status::kOk) {
        bool found = false;
        while (searched < m_boot.m_cluster_count) {
            if (!is_data_cluster(candidate, m_boot.m_cluster_count)) {
                candidate = kFirstDataCluster;  // wrap around once
            }
            uint32_t value = 0;
            status = fat_entry(candidate, value);
            if (status != Status::kOk) {
                break;
            }
            ++searched;
            if (value == kFreeCluster) {
                found = true;
                break;
            }
            ++candidate;
        }
        if (status != Status::kOk) {
            break;
        }
        if (!found) {
            status = Status::kNoSpace;  // the free count was too high: no cluster left
            break;
        }
        status = set_fat_entry(candidate, kEndOfChain);
        if (status == Status::kOk && tail != kNoCluster) {
            status = set_fat_entry(tail, candidate);
            if (status != Status::kOk) {
                // Not linked, so not among the clusters given back below.
                static_cast<void>(set_fat_entry(candidate, kFreeCluster));
            }
        }
        if (status != Status::kOk) {
            break;
        }
        if (head == kNoCluster) {
            head = candidate;
        }
        tail = candidate;
        ++allocated;
        --m_free_clusters;
        if (zero) {
            status = zero_cluster(candidate);
        }
        ++candidate;
    }
    if (status == Status::kOk && previous != kNoCluster) {
        status = set_fat_entry(previous, head);
    }
    if (status != Status::kOk) {
        // Gives back what this call took, so the FAT is as it was.
        uint32_t cluster = head;
        for (uint32_t i = 0; i < allocated; ++i) {
            uint32_t next = 0;
            Link link = Link::kEnd;
            if (next_link(cluster, next, link) != Status::kOk ||
                set_fat_entry(cluster, kFreeCluster) != Status::kOk) {
                break;
            }
            ++m_free_clusters;
            cluster = next;
        }
        if (previous != kNoCluster) {
            static_cast<void>(set_fat_entry(previous, kEndOfChain));
        }
        return status;
    }
    m_next_free = is_data_cluster(candidate, m_boot.m_cluster_count) ? candidate
                                                                     : kFirstDataCluster;
    m_fsinfo_dirty = true;
    m_stats.m_clusters_allocated += count;
    first = head;
    last = tail;
    return Status::kOk;
}

Status Volume::free_chain(uint32_t first, uint32_t count) {
    if (m_read_only) {
        return Status::kReadOnly;
    }
    uint32_t cluster = first;
    for (uint32_t i = 0; i < count; ++i) {
        if (!is_data_cluster(cluster, m_boot.m_cluster_count)) {
            return corrupt("freeing a cluster that does not exist", cluster,
                           classify(cluster, m_boot.m_cluster_count));
        }
        uint32_t next = 0;
        Link link = Link::kEnd;
        if (const Status status = next_link(cluster, next, link); status != Status::kOk) {
            return status;
        }
        if (const Status status = set_fat_entry(cluster, kFreeCluster); status != Status::kOk) {
            return status;
        }
        ++m_free_clusters;
        ++m_stats.m_clusters_freed;
        m_fsinfo_dirty = true;
        if (cluster < m_next_free) {
            m_next_free = cluster;  // reuse low clusters first
        }
        if (i + 1 < count) {
            if (link != Link::kNext) {
                return corrupt("chain ended early while freeing", cluster, link);
            }
            cluster = next;
        }
    }
    return Status::kOk;
}

Status Volume::flush_fat() {
    return m_cache.flush();  // only FAT sectors are ever dirty
}

Status Volume::commit() {
    if (m_read_only) {
        return Status::kOk;
    }
    if (const Status status = flush_fat(); status != Status::kOk) {
        return status;
    }
    if (m_fsinfo.m_valid && m_fsinfo_dirty) {
        uint8_t fields[8] = {};
        store32(fields, 0, m_free_clusters);
        store32(fields, 4, m_next_free);
        const uint64_t offset =
            (uint64_t{m_boot.m_fsinfo_sector} << m_boot.m_sector_shift) + kOffFsInfoFree;
        const io::Result result =
            io::write_bytes(m_device, offset, lib::Span<const uint8_t>{fields, sizeof(fields)});
        if (!result.ok()) {
            return io_failed(result, "FSInfo update");
        }
        m_fsinfo_dirty = false;
    }
    const io::Result flushed = io::flush(m_device);
    if (!flushed.ok()) {
        return io_failed(flushed, "flush");
    }
    return Status::kOk;
}

// ---- Directory slots --------------------------------------------------------------------

Status Volume::slot_position(uint32_t directory, uint32_t slot, uint64_t& lba, uint32_t& offset) {
    const uint64_t byte = uint64_t{slot} * kEntryBytes;
    const uint64_t index = byte >> m_boot.m_cluster_shift;
    uint32_t cluster = directory;
    for (uint64_t i = 0; i < index; ++i) {
        uint32_t next = 0;
        Link link = Link::kEnd;
        if (const Status status = next_link(cluster, next, link); status != Status::kOk) {
            return status;
        }
        if (link != Link::kNext) {
            return link == Link::kEnd ? Status::kNotFound
                                      : corrupt("broken directory chain", cluster, link);
        }
        cluster = next;
    }
    const uint32_t within = static_cast<uint32_t>(byte & (m_boot.cluster_bytes() - 1));
    lba = cluster_sector(m_boot, cluster) + (within >> m_boot.m_sector_shift);
    offset = within & (m_boot.m_bytes_per_sector - 1);
    return Status::kOk;
}

Status Volume::read_entry(uint64_t lba, uint32_t offset, uint8_t (&out)[kEntryBytes]) {
    uint8_t* sector = nullptr;
    if (const Status status = m_cache.get(lba, sector); status != Status::kOk) {
        return status;
    }
    memcpy(out, sector + offset, kEntryBytes);
    return Status::kOk;
}

Status Volume::write_entry(uint64_t lba, uint32_t offset, const uint8_t (&entry)[kEntryBytes]) {
    if (m_read_only) {
        return Status::kReadOnly;
    }
    uint8_t* sector = nullptr;
    if (const Status status = m_cache.get(lba, sector); status != Status::kOk) {
        return status;
    }
    memcpy(sector + offset, entry, kEntryBytes);
    const Status status = m_cache.write_through(lba);
    if (status != Status::kOk) {
        // Reported as failed, but stored or not? The disk decides, as in
        // delete_slots() (the cache has dropped the sector): callers that undo
        // a change must not undo one that happened.
        uint8_t stored[kEntryBytes] = {};
        if (read_entry(lba, offset, stored) == Status::kOk &&
            memcmp(stored, entry, kEntryBytes) == 0) {
            return Status::kOk;
        }
    }
    return status;
}

Status Volume::write_slot(uint32_t directory, uint32_t slot, lib::Span<const uint8_t> entry) {
    uint64_t lba = 0;
    uint32_t offset = 0;
    if (const Status status = slot_position(directory, slot, lba, offset); status != Status::kOk) {
        return status;
    }
    uint8_t bytes[kEntryBytes] = {};
    memcpy(bytes, entry.data(), kEntryBytes);
    return write_entry(lba, offset, bytes);
}

Status Volume::delete_slots(uint32_t directory, uint32_t first, uint32_t last) {
    // From the short entry back, one store per sector: the first one removes
    // the file, and nothing after it can bring it back or leave it half there.
    uint32_t slot = last;
    bool removed = false;
    for (;;) {
        uint64_t lba = 0;
        uint32_t offset = 0;
        uint8_t* sector = nullptr;
        Status status = slot_position(directory, slot, lba, offset);
        if (status == Status::kOk) {
            status = m_cache.get(lba, sector);
        }
        if (status == Status::kOk) {
            const uint32_t last_offset = offset;
            sector[offset] = kEntryDeleted;
            while (slot != first && offset != 0) {
                --slot;
                offset -= kEntryBytes;
                sector[offset] = kEntryDeleted;
            }
            status = m_cache.write_through(lba);
            if (status != Status::kOk && !removed) {
                // Reported as failed, but stored or not? The disk decides (the
                // cache has dropped the sector).
                uint8_t entry[kEntryBytes] = {};
                if (read_entry(lba, last_offset, entry) == Status::kOk &&
                    entry[0] == kEntryDeleted) {
                    status = Status::kOk;
                }
            }
        }
        if (status != Status::kOk) {
            if (!removed) {
                return status;
            }
            log::warn("fat32: %s: the long name entries of a removed entry stay behind (slots "
                      "%u-%u of the directory at cluster %u)",
                      m_device_name.view(), first, slot, directory);
            return Status::kOk;
        }
        removed = true;
        if (slot == first) {
            return Status::kOk;
        }
        --slot;
    }
}

bool Volume::retract_slots(uint32_t directory, uint32_t first, uint32_t last) {
    if (delete_slots(directory, first, last) == Status::kOk) {
        return true;
    }
    uint64_t lba = 0;
    uint32_t offset = 0;
    uint8_t entry[kEntryBytes] = {};
    return slot_position(directory, last, lba, offset) == Status::kOk &&
           read_entry(lba, offset, entry) == Status::kOk && !live_entry(entry);
}

bool Volume::restore_entry(uint64_t lba, uint32_t offset, const uint8_t (&bytes)[kEntryBytes]) {
    uint8_t entry[kEntryBytes] = {};
    if (read_entry(lba, offset, entry) != Status::kOk) {
        return false;
    }
    return memcmp(entry, bytes, kEntryBytes) == 0 ||
           write_entry(lba, offset, bytes) == Status::kOk;
}

void Volume::stop_writes(lib::StringView what) {
    if (m_read_only) {
        return;
    }
    // The FAT's changes so far belong to finished operations; what the device
    // does not take any more is dropped, so that reads show the disk.
    static_cast<void>(flush_fat());
    m_read_only = true;
    m_cache.discard();
    log::error("fat32: %s: %s: read-only until it is mounted again; check the volume with a FAT "
               "repair tool first",
               m_device_name.view(), what);
}

Status Volume::scan(uint32_t directory, ScanPosition& position, Entry& out) {
    const uint32_t entries_shift = m_boot.m_cluster_shift - 5;  // slots per cluster, log2
    uint32_t cluster = position.m_cluster == kNoCluster ? directory : position.m_cluster;
    uint32_t cluster_index = position.m_cluster == kNoCluster ? 0 : position.m_cluster_index;

    // Long name entries seen just before the short entry they belong to.
    bool long_active = false;
    uint32_t long_expect = 0;  // the ordinal the next long entry must have
    uint8_t long_checksum = 0;
    uint32_t long_first_slot = 0;
    size_t long_length = 0;
    bool long_usable = true;  // ASCII, allowed characters, at most kMaxName
    char long_name[kMaxName + 1] = {};

    for (;;) {
        const uint32_t slot = position.m_slot;
        const uint32_t index = slot >> entries_shift;
        while (cluster_index < index) {
            uint32_t next = 0;
            Link link = Link::kEnd;
            if (const Status status = next_link(cluster, next, link); status != Status::kOk) {
                return status;
            }
            if (link == Link::kEnd) {
                position.m_cluster = cluster;
                position.m_cluster_index = cluster_index;
                return Status::kNotFound;  // the end of the directory's chain
            }
            if (link != Link::kNext) {
                return corrupt("broken directory chain", cluster, link);
            }
            cluster = next;
            ++cluster_index;
        }
        // After the chain's end was looked for: a directory may have exactly
        // kMaxDirectoryEntries slots and no end mark.
        if (slot >= kMaxDirectoryEntries) {
            return corrupt("directory beyond 65536 entries", cluster, Link::kNext);
        }
        const uint32_t within = (slot << 5) & (m_boot.cluster_bytes() - 1);
        const uint64_t lba = cluster_sector(m_boot, cluster) + (within >> m_boot.m_sector_shift);
        const uint32_t offset = within & (m_boot.m_bytes_per_sector - 1);
        uint8_t* sector = nullptr;
        if (const Status status = m_cache.get(lba, sector); status != Status::kOk) {
            return status;
        }
        uint8_t raw[kEntryBytes] = {};
        memcpy(raw, sector + offset, kEntryBytes);
        position.m_cluster = cluster;
        position.m_cluster_index = cluster_index;
        if (raw[0] == kEntryEnd) {
            return Status::kNotFound;  // stays on the end mark
        }
        position.m_slot = slot + 1;
        if (raw[0] == kEntryDeleted) {
            long_active = false;
            continue;
        }
        const lib::Span<const uint8_t> entry{raw, kEntryBytes};
        if (is_long_name_entry(raw[kOffAttributes])) {
            const uint32_t ordinal = raw[kOffLongOrdinal] & kLongNameOrdinalMask;
            if ((raw[kOffLongOrdinal] & kLongNameLast) != 0) {
                // The last part of a name comes first on disk.
                long_active = false;
                if (ordinal == 0 || ordinal > kMaxLongNameEntries) {
                    continue;
                }
                size_t units = kLongNameChars;
                for (size_t i = 0; i < kLongNameChars; ++i) {
                    if (long_name_unit(entry, i) == 0x0000) {
                        units = i;
                        break;
                    }
                }
                long_length = (ordinal - 1) * kLongNameChars + units;
                if (long_length == 0 || long_length > kMaxLongName) {
                    continue;
                }
                long_active = true;
                long_checksum = raw[kOffLongChecksum];
                long_first_slot = slot;
                long_usable = long_length <= kMaxName;
            } else if (!long_active || ordinal == 0 || ordinal != long_expect ||
                       raw[kOffLongChecksum] != long_checksum) {
                long_active = false;  // an orphan
                continue;
            }
            long_expect = ordinal - 1;
            const size_t base = (ordinal - 1) * kLongNameChars;
            for (size_t i = 0; i < kLongNameChars && base + i < long_length; ++i) {
                const uint16_t unit = long_name_unit(entry, i);
                const char c = static_cast<char>(unit);
                if (unit > 0x7E || !is_long_name_char(c)) {
                    long_usable = false;
                } else if (base + i < kMaxName) {
                    long_name[base + i] = c;
                }
            }
            continue;
        }
        if ((raw[kOffAttributes] & kAttrVolumeId) != 0 || is_dot_entry(entry)) {
            long_active = false;  // the volume label, "." and ".."
            continue;
        }

        out = Entry{};
        out.m_slot = slot;
        out.m_lba = lba;
        out.m_offset = offset;
        memcpy(out.m_raw, raw, kEntryBytes);
        out.m_short_length = format_short_name(entry, out.m_short);
        const bool long_valid =
            long_active && long_expect == 0 && long_checksum == short_name_checksum(entry);
        out.m_first_slot = long_valid ? long_first_slot : slot;
        if (long_valid && long_usable) {
            for (size_t i = 0; i < long_length; ++i) {
                out.m_name[i] = long_name[i];
            }
            out.m_name_length = long_length;
        } else {
            for (size_t i = 0; i < out.m_short_length; ++i) {
                out.m_name[i] = out.m_short[i];
            }
            out.m_name_length = out.m_short_length;
        }
        out.m_name[out.m_name_length] = '\0';
        return Status::kOk;
    }
}

Status Volume::find(uint32_t directory, lib::StringView name, Entry& out) {
    ScanPosition position;
    for (;;) {
        if (const Status status = scan(directory, position, out); status != Status::kOk) {
            return status;
        }
        if (equal_ignore_case(name, out.name()) || equal_ignore_case(name, out.short_name())) {
            return Status::kOk;
        }
    }
}

Status Volume::short_name_used(uint32_t directory, const uint8_t (&name)[kShortNameBytes],
                               uint32_t ignore, bool& used) {
    used = false;
    ScanPosition position;
    Entry entry;
    for (;;) {
        const Status status = scan(directory, position, entry);
        if (status == Status::kNotFound) {
            return Status::kOk;
        }
        if (status != Status::kOk) {
            return status;
        }
        if (entry.m_slot != ignore && memcmp(entry.m_raw, name, kShortNameBytes) == 0) {
            used = true;
            return Status::kOk;
        }
    }
}

Status Volume::free_slots(uint32_t directory, uint32_t count, uint32_t& first_slot) {
    const uint32_t per_cluster = m_boot.cluster_bytes() / kEntryBytes;
    uint32_t run_start = 0;
    uint32_t run = 0;
    uint32_t slot = 0;
    uint32_t cluster = directory;
    uint32_t clusters = 1;
    // Each slot's own first byte decides: free (0x00 or 0xE5) or in use.
    for (;;) {
        for (uint32_t i = 0; i < per_cluster; ++i, ++slot) {
            const uint32_t within = i * kEntryBytes;
            const uint64_t lba =
                cluster_sector(m_boot, cluster) + (within >> m_boot.m_sector_shift);
            uint8_t* sector = nullptr;
            if (const Status status = m_cache.get(lba, sector); status != Status::kOk) {
                return status;
            }
            const uint8_t first = sector[within & (m_boot.m_bytes_per_sector - 1)];
            if (first == kEntryEnd || first == kEntryDeleted) {
                if (run == 0) {
                    run_start = slot;
                }
                if (++run == count) {
                    first_slot = run_start;
                    return Status::kOk;
                }
            } else {
                run = 0;
            }
        }
        uint32_t next = 0;
        Link link = Link::kEnd;
        if (const Status status = next_link(cluster, next, link); status != Status::kOk) {
            return status;
        }
        if (link == Link::kEnd) {
            break;
        }
        if (link != Link::kNext) {
            return corrupt("broken directory chain", cluster, link);
        }
        cluster = next;
        if (++clusters > max_directory_clusters()) {
            return corrupt("directory chain too long, or a loop", cluster, Link::kNext);
        }
    }
    // Grow the directory: the free run at its end continues into new,
    // zeroed clusters.
    while (run < count) {
        if (clusters + 1 > max_directory_clusters()) {
            return Status::kNoSpace;  // 65536 entries
        }
        uint32_t added = kNoCluster;
        uint32_t added_last = kNoCluster;
        if (const Status status = allocate_chain(cluster, 1, true, added, added_last);
            status != Status::kOk) {
            return status;
        }
        if (run == 0) {
            run_start = slot;
        }
        run += per_cluster;
        slot += per_cluster;
        cluster = added;
        ++clusters;
    }
    first_slot = run_start;
    return Status::kOk;
}

Status Volume::choose_short_name(uint32_t directory, lib::StringView name, uint32_t ignore,
                                 uint8_t (&out)[kShortNameBytes], bool& needs_long) {
    // The name itself if it is an upper-case 8.3 name (no long name entries
    // then); the name in upper case if only its case keeps it from being one
    // ("inner.txt": INNER.TXT, as Windows does) and that is free; otherwise
    // its basis with the first free numeric tail ("LONGFI~1.TXT").
    needs_long = !exact_short_name(name, out);
    if (!needs_long) {
        return Status::kOk;
    }
    char upper[kMaxName] = {};
    for (size_t i = 0; i < name.size() && i < kMaxName; ++i) {
        upper[i] = to_upper(name[i]);
    }
    if (exact_short_name(lib::StringView{upper, name.size()}, out)) {
        bool used = true;
        if (const Status status = short_name_used(directory, out, ignore, used);
            status != Status::kOk) {
            return status;
        }
        if (!used) {
            return Status::kOk;
        }
    }
    uint8_t basis[kShortNameBytes] = {};
    short_name_basis(name, basis);
    for (uint32_t n = 1; n <= 999'999; ++n) {
        memcpy(out, basis, kShortNameBytes);
        apply_numeric_tail(out, n);
        bool used = true;
        if (const Status status = short_name_used(directory, out, ignore, used);
            status != Status::kOk) {
            return status;
        }
        if (!used) {
            return Status::kOk;
        }
    }
    return Status::kNoSpace;
}

Status Volume::write_entries(uint32_t directory, uint32_t first_slot, lib::StringView name,
                             uint32_t long_entries, const uint8_t (&short_entry)[kEntryBytes]) {
    // The long name entries, last part first, then the short entry.
    const uint8_t checksum =
        short_name_checksum(lib::Span<const uint8_t>{short_entry, kShortNameBytes});
    uint8_t entry[kEntryBytes] = {};
    Status status = Status::kOk;
    for (uint32_t i = 0; status == Status::kOk && i < long_entries; ++i) {
        store_long_name_entry(entry, name, long_entries - i, i == 0, checksum);
        status = write_slot(directory, first_slot + i, entry);
    }
    if (status == Status::kOk) {
        status = write_slot(directory, first_slot + long_entries,
                            lib::Span<const uint8_t>{short_entry, kEntryBytes});
    }
    if (status != Status::kOk &&
        !retract_slots(directory, first_slot, first_slot + long_entries)) {
        stop_writes("an entry that failed to be written may still be in its directory");
    }
    return status;
}

Status Volume::is_empty(uint32_t directory, bool& empty) {
    ScanPosition position;
    Entry entry;
    const Status status = scan(directory, position, entry);
    if (status == Status::kNotFound) {
        empty = true;
        return Status::kOk;
    }
    empty = false;
    return status;
}

// ---- Nodes ------------------------------------------------------------------------------

Status Volume::child_node(FatNode& parent, const Entry& entry, FatNode*& out) {
    for (FatNode* node = parent.m_first_child; node != nullptr; node = node->m_next_sibling) {
        if (node->m_slot == entry.m_slot) {
            out = node;
            return Status::kOk;
        }
    }
    FatNode* const node = heap::create<FatNode>(*this, parent, entry, next_id());
    if (node == nullptr) {
        return Status::kNoMemory;
    }
    node->m_next_sibling = parent.m_first_child;
    parent.m_first_child = node;
    node->m_next_all = m_all_nodes;
    m_all_nodes = node;
    ++m_stats.m_nodes;
    out = node;
    return Status::kOk;
}

void Volume::destroy_nodes() {
    FatNode* node = m_all_nodes;
    while (node != nullptr) {
        FatNode* const next = node->m_next_all;
        heap::destroy(node);
        node = next;
    }
    m_all_nodes = nullptr;
    m_root = nullptr;
    m_stats.m_nodes = 0;
}

void Volume::timestamp(uint16_t& date, uint16_t& time, uint8_t& tenths) const {
    drivers::rtc::DateTime now;
    if (drivers::rtc::read(now) == drivers::rtc::Status::kOk) {
        date = encode_date(now.m_year, now.m_month, now.m_day);
        time = encode_time(now.m_hour, now.m_minute, now.m_second);
        tenths = encode_tenths(now.m_second);
        return;
    }
    date = encode_date(1980, 1, 1);
    time = 0;
    tenths = 0;
}

// ---- Mounting -----------------------------------------------------------------------------

Status Volume::scan_fat() {
    const uint32_t shift = m_boot.m_sector_shift;
    const uint32_t per_call = static_cast<uint32_t>(kTransferBytes >> shift);
    const uint64_t first = uint64_t{m_boot.m_first_fat_sector} +
                           uint64_t{m_boot.m_active_fat} * m_boot.m_fat_sectors;
    const uint64_t entries = uint64_t{m_boot.m_cluster_count} + kFirstDataCluster;
    uint64_t entry = 0;
    uint32_t free = 0;
    uint32_t bad = 0;
    for (uint32_t sector = 0; sector < m_boot.m_fat_sectors && entry < entries;) {
        const uint32_t count = min_u32(per_call, m_boot.m_fat_sectors - sector);
        const size_t bytes = size_t{count} << shift;
        if (const Status status =
                read_sectors(first + sector, count, lib::Span<uint8_t>{m_transfer, bytes});
            status != Status::kOk) {
            return status;
        }
        const lib::Span<const uint8_t> view{m_transfer, bytes};
        for (size_t i = 0; i + 4 <= bytes && entry < entries; i += 4, ++entry) {
            const uint32_t value = load32(view, i) & kEntryMask;
            if (entry == 0) {
                m_fat0 = value;
            } else if (entry == 1) {
                m_fat1 = value;
            } else if (value == kFreeCluster) {
                ++free;
            } else if (value == kBadCluster) {
                ++bad;
            }
        }
        sector += count;
    }
    m_free_clusters = free;
    m_free_at_mount = free;
    m_bad_clusters = bad;
    return Status::kOk;
}

Status Volume::start(lib::StringView device_name) {
    m_device_name.append(device_name);
    // Held open while mounted: the registry then refuses to unregister it.
    block::BlockDevice* device = nullptr;
    if (storage::open(m_device, device) != storage::Status::kOk) {
        return Status::kNotFound;
    }
    m_holding_device = true;
    m_cache.init(*this, m_boot.m_bytes_per_sector);

    const lib::Span<uint8_t> sector{m_transfer, m_boot.m_bytes_per_sector};
    if (const Status status = read_sectors(m_boot.m_fsinfo_sector, 1, sector);
        status != Status::kOk) {
        return status;
    }
    m_fsinfo = parse_fsinfo(lib::Span<const uint8_t>{m_transfer, m_boot.m_bytes_per_sector});
    if (const Status status = scan_fat(); status != Status::kOk) {
        return status;
    }
    m_next_free = m_fsinfo.m_valid && is_data_cluster(m_fsinfo.m_next_free, m_boot.m_cluster_count)
                      ? m_fsinfo.m_next_free
                      : kFirstDataCluster;
    // FSInfo is rewritten at the first change if its free count was wrong.
    m_fsinfo_dirty = m_fsinfo.m_valid && m_fsinfo.m_free_count != m_free_clusters;

    m_root = heap::create<FatNode>(*this, m_boot.m_root_cluster, next_id());
    if (m_root == nullptr) {
        return Status::kNoMemory;
    }
    m_root->m_next_all = m_all_nodes;
    m_all_nodes = m_root;
    m_stats.m_nodes = 1;
    if (const Status status = m_root->check_chain(); status != Status::kOk) {
        return status;
    }
    if (!register_volume(this)) {
        return Status::kBusy;
    }
    return Status::kOk;
}

void Volume::abandon() {
    destroy_nodes();
    unregister_volume(this);
    if (m_holding_device) {
        storage::close(m_device);
        m_holding_device = false;
    }
}

Status Volume::usage(Usage& out) {
    out = Usage{};
    out.m_block_size = m_boot.cluster_bytes();
    out.m_total_blocks = m_boot.m_cluster_count;
    out.m_free_blocks = m_free_clusters;
    out.m_bad_blocks = m_bad_clusters;
    out.m_total_bytes = uint64_t{m_boot.m_cluster_count} << m_boot.m_cluster_shift;
    out.m_free_bytes = uint64_t{m_free_clusters} << m_boot.m_cluster_shift;
    return Status::kOk;
}

Status Volume::sync() {
    io::DeviceGuard guard;
    if (guard.acquire(m_device) != io::Status::kOk) {
        return Status::kBusy;
    }
    return commit();
}

Status Volume::invalidate_caches() {
    io::DeviceGuard guard;
    if (guard.acquire(m_device) != io::Status::kOk) {
        return Status::kBusy;
    }
    if (const Status status = commit(); status != Status::kOk) {
        return status;
    }
    log_cache("cache dropped");
    return m_cache.invalidate_all();
}

void Volume::log_cache(lib::StringView when) const {
    const SectorCache::Stats cache = m_cache.stats();
    log::info("fat32: %s: %s: %u hits, %u misses, %u replaced, %u stores, %u of %u slots used",
              m_device_name.view(), when, cache.m_hits, cache.m_misses, cache.m_replaced,
              cache.m_stores, cache.m_used, cache.m_slots);
}

Status Volume::unmount() {
    if (const Status status = sync(); status != Status::kOk) {
        return status;
    }
    log_cache("sector cache at unmount");
    abandon();
    heap::destroy(this);
    return Status::kOk;
}

VolumeInfo Volume::info() const {
    VolumeInfo info;
    info.m_device = m_device;
    info.m_boot = m_boot;
    info.m_read_only = m_read_only;
    info.m_fsinfo = m_fsinfo;
    info.m_free_clusters = m_free_clusters;
    info.m_free_at_mount = m_free_at_mount;
    info.m_bad_clusters = m_bad_clusters;
    info.m_next_free = m_next_free;
    info.m_fat0 = m_fat0;
    info.m_fat1 = m_fat1;
    info.m_stats = m_stats;
    info.m_cache = m_cache.stats();
    return info;
}

}  // namespace detail

// ---- The public interface (fs/fat32.hpp) --------------------------------------------------

Status probe(storage::DeviceId id, Probe& out) {
    out = Probe{};
    io::DeviceInfo info;
    if (io::device_info(id, info) != io::Status::kOk) {
        return Status::kNotFound;
    }
    out.m_device_sectors = info.m_geometry.m_sector_count;
    out.m_device_sector_size = info.m_geometry.m_sector_size;
    uint8_t sector[kBootSectorBytes] = {};
    out.m_read = io::read_bytes(id, 0, sector);
    if (!out.m_read.ok()) {
        return Status::kIoError;
    }
    out.m_check = parse_boot_sector(sector, out.m_boot);
    if (out.m_check != BootCheck::kOk) {
        return Status::kNotSupported;
    }
    // Sectors are counted in the device's own size, and the volume must lie
    // inside the device: then no request it makes can leave it.
    if (out.m_boot.m_bytes_per_sector != out.m_device_sector_size) {
        out.m_check = BootCheck::kSectorSizeMismatch;
        return Status::kNotSupported;
    }
    if (out.m_boot.m_total_sectors > out.m_device_sectors) {
        out.m_check = BootCheck::kLargerThanDevice;
        return Status::kNotSupported;
    }
    return Status::kOk;
}

Status mount(storage::DeviceId id, const MountOptions& options, FileSystem*& out) {
    if (detail::volume_on(id) != nullptr) {
        return Status::kBusy;
    }
    Probe found;
    if (const Status status = probe(id, found); status != Status::kOk) {
        return status;
    }
    io::DeviceInfo info;
    if (io::device_info(id, info) != io::Status::kOk) {
        return Status::kNotFound;
    }
    const bool device_read_only = (info.m_capabilities & block::kCapabilityWrite) == 0;
    detail::Volume* const volume =
        heap::create<detail::Volume>(id, found.m_boot, options.m_read_only || device_read_only);
    if (volume == nullptr) {
        return Status::kNoMemory;
    }
    if (const Status status = volume->start(info.m_name.view()); status != Status::kOk) {
        volume->abandon();
        heap::destroy(volume);
        return status;
    }
    out = volume;
    return Status::kOk;
}

bool volume_info(FileSystem& fs, VolumeInfo& out) {
    if (!detail::is_mounted_volume(&fs)) {
        return false;
    }
    out = static_cast<detail::Volume&>(fs).info();
    return true;
}

Status chain_info(Node& node, ChainInfo& out) {
    out = ChainInfo{};
    if (!detail::is_mounted_volume(node.file_system())) {
        return Status::kNotSupported;
    }
    auto& fat_node = static_cast<detail::FatNode&>(node);
    detail::Volume& volume = fat_node.m_volume;
    if (fat_node.m_directory) {
        return volume.walk_chain(fat_node.m_first_cluster, 0, volume.max_directory_clusters(),
                                 out);
    }
    const uint32_t expected = static_cast<uint32_t>(
        (uint64_t{fat_node.m_file_size} + volume.m_boot.cluster_bytes() - 1) >>
        volume.m_boot.m_cluster_shift);
    return volume.walk_chain(fat_node.m_first_cluster, expected, 0, out);
}

}  // namespace valk::fs::fat32
