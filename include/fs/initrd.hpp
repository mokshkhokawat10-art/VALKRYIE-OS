#pragma once

// The initial RAM disk (ROADMAP 5.5, ARCHITECTURE.md §8): a USTAR archive that
// GRUB loads as a Multiboot2 module ("module2 /boot/initrd.tar initrd"). Its
// files and directories are copied into the mounted root file system at boot,
// so the archive's memory is not needed afterwards.

#include <stddef.h>
#include <stdint.h>

#include "fs/node.hpp"
#include "fs/ustar.hpp"
#include "lib/span.hpp"

namespace valk::fs::initrd {

struct Result {
    size_t m_files = 0;
    size_t m_directories = 0;
    size_t m_skipped = 0;  // links, devices and other entry types
    uint64_t m_bytes = 0;
    // The first failure, if any, and the entry it happened at.
    ustar::Status m_archive_status = ustar::Status::kEnd;
    Status m_fs_status = Status::kOk;
    char m_failed_path[ustar::kMaxPathLength + 1] = {};
};

// Unpacks `archive` into the VFS, which must be mounted. Entries are created
// as the archive lists them, missing parent directories on the way; a file
// that exists already is overwritten. Stops at the first error. True if the
// whole archive was unpacked.
[[nodiscard]] bool unpack(lib::Span<const char> archive, Result& result);

}  // namespace valk::fs::initrd
