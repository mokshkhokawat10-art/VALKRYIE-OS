#pragma once

// The FAT32 file system (ROADMAP 9.4, ARCHITECTURE.md §8): a disk file system
// on a registered block device, normally an MBR partition (ata0p1), reached
// through the storage I/O manager (storage/io.hpp) only. The on-disk format
// is fs/fat32_format.hpp.
//
// - mount() checks the boot sector and the BPB, reads FSInfo, scans the whole
//   FAT once (free and bad clusters; FSInfo's free count is only a hint) and
//   returns a fs::FileSystem whose nodes are fs::Node objects: the VFS mounts
//   it (fs/vfs.hpp; fs/mounts.hpp does both). It holds the device open, so
//   the device cannot be unregistered while mounted.
// - Files and directories: 8.3 and long names (ASCII), subdirectories, files
//   over many clusters, create, read, write, append, truncate, remove (files
//   and empty directories). Names compare without regard to case. Since
//   ROADMAP 9.5 also rename and move, attributes and timestamps (metadata(),
//   set_attributes()), and FAT's read-only attribute enforced.
// - Write-through: when a call returns, its data, the FAT (every copy), the
//   directory entries and FSInfo are on the device and FLUSH CACHE was sent.
//   A multi-step change holds the disk's lock (io::DeviceGuard) throughout.
//   FAT and directory sectors go through a bounded sector cache
//   (fs/sector_cache.hpp, ROADMAP 9.5); file data does not.
// - Every cluster number read from the disk is checked before use: a chain
//   must consist of data clusters, end with an end-of-chain mark and be
//   exactly as long as its file (a loop never ends, so it is caught); free,
//   bad or reserved values inside a chain, and numbers past the volume, are
//   kCorrupt, and the file's data is then neither read nor written nor freed.
// - The volume's sectors only: every request is volume-relative, checked
//   against the BPB's total sectors, which must fit in the device; a
//   partition device refuses anything beyond its end (ROADMAP 9.3).
//
// Callers hold the VFS lock (fs::VfsGuard). Not in interrupt context.

#include <stddef.h>
#include <stdint.h>

#include "fs/fat32_format.hpp"
#include "fs/filesystem.hpp"
#include "fs/node.hpp"
#include "fs/sector_cache.hpp"
#include "storage/io.hpp"
#include "storage/registry.hpp"

namespace valk::fs::fat32 {

inline constexpr lib::StringView kTypeName = "fat32";

// What probe() found on a device.
struct Probe {
    BootCheck m_check = BootCheck::kTooShort;  // kOk: a FAT32 volume
    BootSector m_boot;                         // on kOk
    storage::io::Result m_read;                // reading sector 0
    uint64_t m_device_sectors = 0;
    uint32_t m_device_sector_size = 0;
};

// Reads sector 0 of device `id` and checks it for a FAT32 boot sector that
// fits the device. kOk (FAT32: out.m_boot), kNotSupported (something else:
// out.m_check says why), kNotFound (no such device), kIoError.
[[nodiscard]] Status probe(storage::DeviceId id, Probe& out);

struct MountOptions {
    bool m_read_only = false;  // also forced by a read-only device
};

// Mounts the FAT32 volume on device `id`: probe(), FSInfo, the FAT scan, the
// root directory. kNotSupported, kNotFound, kIoError, kCorrupt (the root's
// chain), kNoMemory, kBusy (a FAT32 volume is already mounted from `id`).
[[nodiscard]] Status mount(storage::DeviceId id, const MountOptions& options, FileSystem*& out);

// Counters of one mounted volume.
struct Stats {
    uint64_t m_sectors_read = 0;
    uint64_t m_sectors_written = 0;
    uint64_t m_fat_sectors_written = 0;  // each FAT copy counted
    uint64_t m_clusters_allocated = 0;
    uint64_t m_clusters_freed = 0;
    uint64_t m_nodes = 0;                // node objects alive (the root included)
    uint64_t m_corrupt = 0;              // calls that found broken structures
    uint64_t m_io_errors = 0;
};

// The state of a mounted FAT32 volume.
struct VolumeInfo {
    storage::DeviceId m_device = storage::kNoDevice;
    BootSector m_boot;
    bool m_read_only = false;
    FsInfo m_fsinfo;                   // as found at mount
    uint32_t m_free_clusters = 0;      // now
    uint32_t m_free_at_mount = 0;      // counted by the FAT scan
    uint32_t m_bad_clusters = 0;
    uint32_t m_next_free = 0;          // where the next allocation starts looking
    uint32_t m_fat0 = 0;               // FAT entries 0 and 1 (media, flags)
    uint32_t m_fat1 = 0;
    Stats m_stats;
    SectorCache::Stats m_cache;        // FAT and directory sectors (ROADMAP 9.5)
};

// False unless `fs` came from mount().
[[nodiscard]] bool volume_info(FileSystem& fs, VolumeInfo& out);

// The chain of a node of a mounted FAT32 volume, for diagnostics: its first
// cluster and how many clusters it has (checked as a file read would).
// kOk, kCorrupt (out holds what was found before the fault), kNotSupported
// (not a FAT32 node).
struct ChainInfo {
    uint32_t m_first_cluster = 0;
    uint32_t m_clusters = 0;
    uint32_t m_last_cluster = 0;
    Link m_fault = Link::kEnd;  // kCorrupt: what broke the chain
};
[[nodiscard]] Status chain_info(Node& node, ChainInfo& out);

}  // namespace valk::fs::fat32
