#pragma once

// Access control of the VFS (ROADMAP 9.5, ARCHITECTURE.md §8): one place
// that decides whether an operation may touch a file system, so that every
// caller is refused the same way. Two things decide, nothing else:
//
// - the mount's policy: a read-only mount refuses every change
//   (kReadOnly), whatever the device or the file system could do;
// - the entry's own attributes: FAT's read-only bit protects a file's data
//   and its existence (no write, truncate or removal: kPermissionDenied),
//   but not its name, as on other FAT systems.
//
// There are no owners, groups or Unix mode bits: FAT has none, and the
// kernel has no users yet. The VFS asks check_access() before it calls a
// file system; the FAT32 driver still refuses writes on its own when its
// device or its mount is read-only.

#include <stdint.h>

#include "fs/node.hpp"

namespace valk::fs {

enum class Access : uint8_t {
    kRead,           // read a file, list a directory, look up, stat
    kWrite,          // write, append, truncate: a file's data
    kCreate,         // a new entry in a directory
    kRemove,         // an entry removed
    kRename,         // an entry renamed or moved
    kSetAttributes,  // attributes changed
};

// Whether `access` changes the file system.
[[nodiscard]] constexpr bool modifies(Access access) {
    return access != Access::kRead;
}

// How a file system is mounted (fs/vfs.hpp keeps one per mount point).
struct MountPolicy {
    bool m_read_only = false;
};

// The verdict on `access` to an entry with `attributes` (kAttribute...).
[[nodiscard]] constexpr Status check_access(const MountPolicy& policy, Access access,
                                            uint32_t attributes) {
    if (modifies(access) && policy.m_read_only) {
        return Status::kReadOnly;
    }
    if ((access == Access::kWrite || access == Access::kRemove) &&
        (attributes & kAttributeReadOnly) != 0) {
        return Status::kPermissionDenied;
    }
    return Status::kOk;
}

static_assert(check_access(MountPolicy{true}, Access::kRead, kAttributeReadOnly) == Status::kOk);
static_assert(check_access(MountPolicy{true}, Access::kCreate, 0) == Status::kReadOnly);
static_assert(check_access(MountPolicy{true}, Access::kWrite, kAttributeReadOnly) ==
                  Status::kReadOnly,
              "the mount's policy first");
static_assert(check_access(MountPolicy{}, Access::kWrite, kAttributeReadOnly) ==
              Status::kPermissionDenied);
static_assert(check_access(MountPolicy{}, Access::kRemove, kAttributeReadOnly) ==
              Status::kPermissionDenied);
static_assert(check_access(MountPolicy{}, Access::kRename, kAttributeReadOnly) == Status::kOk,
              "a read-only file may still be renamed");
static_assert(check_access(MountPolicy{}, Access::kSetAttributes, kAttributeReadOnly) ==
                  Status::kOk,
              "or made writable again");

}  // namespace valk::fs
