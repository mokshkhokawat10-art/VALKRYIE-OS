#pragma once

// The virtual file system (ROADMAP 5.5, ARCHITECTURE.md §8): the root mount,
// mount points (9.4), and path lookup over the nodes of node.hpp. Paths must
// be normalized (path.hpp): absolute, no "." or "..". Callers resolve
// relative paths first.
//
// Mount points (ROADMAP 9.4): a mounted file system (fs/filesystem.hpp)
// covers an existing directory; a path at or below it continues in the file
// system's root. The longest mount point that is a prefix of a path wins, so
// mounts may nest. The root ramfs stays mounted on "/" for good.
//
// Locking (ROADMAP 9.4): disk file systems sleep in their I/O, so "interrupts
// off", the lock before 9.4, no longer fits. Every VFS call and every use of a
// node happens with the VFS lock held: a VfsGuard, a recursive sleeping lock.
// One thread at a time is inside the VFS; the others wait, with interrupts
// on. Boot code that runs before the scheduler may call the VFS without it.
// A thread whose process is terminated while it holds the lock finishes the
// operation and ends when it releases it (ROADMAP 9.6): no file system is left
// half-changed, and no data the lock protects.
//
// Access control (ROADMAP 9.5, fs/access.hpp): each mount point carries a
// policy (read-only or read-write; the root ramfs is read-write), and every
// changing call below asks check_access() before it reaches a file system:
// create, make_directories, remove, rename, set_attributes, and access() for
// the file services' writes.

#include <stddef.h>
#include <stdint.h>

#include "fs/access.hpp"
#include "fs/filesystem.hpp"
#include "fs/node.hpp"
#include "fs/path.hpp"
#include "lib/string_view.hpp"

namespace valk::fs {

// Holds the VFS lock for its scope. Recursive: a thread that holds it may
// take it again. A waiter sleeps (never before the scheduler runs, and never
// in thread 0); if the holder's thread has ended (which only a bug can do
// since ROADMAP 9.6), the waiter takes the lock over. Releasing it may end the
// calling thread, as above. Not in interrupt context.
class VfsGuard {
public:
    VfsGuard();
    ~VfsGuard();
    VfsGuard(const VfsGuard&) = delete;
    VfsGuard& operator=(const VfsGuard&) = delete;
};

// Whether the calling thread holds the VFS lock.
[[nodiscard]] bool vfs_lock_held();

// Makes `root`, a directory, the root of every path. Once.
void mount_root(Node& root);

[[nodiscard]] bool mounted();

// The node at `path`.
[[nodiscard]] Status lookup(lib::StringView path, Node*& out);

// A new, empty file or directory at `path`; its parent must exist.
[[nodiscard]] Status create(lib::StringView path, NodeType type, Node*& out);

// The directory at `path`, creating it and every missing parent ("mkdir -p").
[[nodiscard]] Status make_directories(lib::StringView path, Node*& out);

// Removes the file or empty directory at `path` (ROADMAP 9.4). kBusy for "/"
// and for a mount point.
[[nodiscard]] Status remove(lib::StringView path);

// Renames or moves `from` to `to` (ROADMAP 9.5): `to`'s parent must exist and
// `to` must not, unless it is `from` itself. kNotFound if `from` does not
// exist, also when both paths are the same; kBusy for "/", a mount point, or a path with a mount point
// below it; kInvalidMove for a directory moved into itself; kCrossDevice
// between two file systems (no copy is made).
[[nodiscard]] Status rename(lib::StringView from, lib::StringView to);

// Replaces the settable attributes of the entry at `path` (ROADMAP 9.5).
[[nodiscard]] Status set_attributes(lib::StringView path, uint32_t attributes);

// The mount policy and access verdict for `access` to `node`, which lies at
// `path` (ROADMAP 9.5): what the file services ask before they write.
[[nodiscard]] Status access(lib::StringView path, const Node& node, Access access);

// The policy of the mount that holds `path`; read-write for the root ramfs,
// read-only for a file system that has stopped writing (ROADMAP 9.6).
[[nodiscard]] MountPolicy policy_of(lib::StringView path);

// ---- Mount points (ROADMAP 9.4) ----------------------------------------------------

inline constexpr size_t kMaxMounts = 8;

struct MountPoint {
    char m_path[kMaxPath + 1] = {};
    size_t m_path_length = 0;
    FileSystem* m_fs = nullptr;
    MountPolicy m_policy;  // ROADMAP 9.5

    [[nodiscard]] lib::StringView path() const { return lib::StringView{m_path, m_path_length}; }
};

// Mounts `fs` on `path`, an existing directory other than "/", under
// `policy`. kNotFound, kNotDirectory, kBusy (already a mount point, or `fs`
// mounted elsewhere), kNoSpace (kMaxMounts in use).
[[nodiscard]] Status mount(lib::StringView path, FileSystem& fs, const MountPolicy& policy);

// Takes the mount off `path` and returns its file system in `out`, which the
// caller then unmounts (FileSystem::unmount()). kNotFound if `path` is not a
// mount point; kBusy if another mount point lies below it.
[[nodiscard]] Status unmount(lib::StringView path, FileSystem*& out);

// The mount points, in the order they were made.
[[nodiscard]] size_t mount_count();
[[nodiscard]] bool mount_at(size_t index, MountPoint& out);

// Whether a file system is mounted on `path` or somewhere below it; always for
// "/" (ROADMAP 9.6). Such a path is neither moved nor removed recursively.
[[nodiscard]] bool holds_mount(lib::StringView path);

// The file system mounted exactly on `path`, or nullptr.
[[nodiscard]] FileSystem* mounted_at(lib::StringView path);

// The mount point `fs` is mounted on, or false.
[[nodiscard]] bool mount_point_of(const FileSystem& fs, MountPoint& out);

// The file system that holds `path` (the longest mount point above it), or
// nullptr for the root ramfs.
[[nodiscard]] FileSystem* file_system_of(lib::StringView path);

}  // namespace valk::fs
