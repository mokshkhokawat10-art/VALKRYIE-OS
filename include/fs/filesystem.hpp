#pragma once

// A mounted file system (ROADMAP 9.4, ARCHITECTURE.md §8): what the VFS's
// mount table (fs/vfs.hpp) holds for a disk file system, FAT32 so far
// (fs/fat32.hpp). The root ramfs is not one: it is mounted on "/" as a bare
// node. A file system owns its nodes (fs/node.hpp); they stay valid until
// unmount() succeeds, and Node::file_system() names their owner, so the
// file services can tell whether a mount is in use.
//
// Every call is made with the VFS lock held (fs::VfsGuard).

#include <stdint.h>

#include "fs/node.hpp"
#include "lib/string_view.hpp"

namespace valk::fs {

// Space on a mounted file system, in its allocation units (clusters).
struct Usage {
    uint32_t m_block_size = 0;      // bytes per allocation unit
    uint64_t m_total_blocks = 0;    // in the data area
    uint64_t m_free_blocks = 0;
    uint64_t m_bad_blocks = 0;      // marked bad, never allocated
    uint64_t m_total_bytes = 0;     // m_total_blocks * m_block_size
    uint64_t m_free_bytes = 0;
};

class FileSystem {
public:
    FileSystem(const FileSystem&) = delete;
    FileSystem& operator=(const FileSystem&) = delete;

    // "fat32".
    [[nodiscard]] virtual lib::StringView type_name() const = 0;
    // The block device it is mounted from ("ata0p1").
    [[nodiscard]] virtual lib::StringView source() const = 0;
    // The volume label, possibly empty.
    [[nodiscard]] virtual lib::StringView label() const = 0;
    [[nodiscard]] virtual bool read_only() const = 0;

    [[nodiscard]] virtual Node& root() = 0;
    [[nodiscard]] virtual Status usage(Usage& out) = 0;

    // Writes whatever is still cached and flushes the device.
    [[nodiscard]] virtual Status sync() = 0;
    // sync(), then forgets every cached sector, so that the next access
    // reads the device again (ROADMAP 9.5).
    [[nodiscard]] virtual Status invalidate_caches() = 0;
    // Syncs, gives the device back and frees the file system with all its
    // nodes. On kOk the object is gone; on a failure it is still usable.
    [[nodiscard]] virtual Status unmount() = 0;

protected:
    constexpr FileSystem() = default;
    // Not virtual: unmount() frees a file system, never a FileSystem pointer.
    ~FileSystem() = default;
};

}  // namespace valk::fs
