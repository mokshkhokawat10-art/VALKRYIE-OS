#pragma once

// File services (ROADMAP 5.1, 5.5): the VFS seen through handles and paths.
//
// Paths are absolute ("/etc/motd") or relative to the current directory; "."
// and ".." work as usual, repeated slashes count as one. Handles are small
// integers from 3 into the calling process's own table (ROADMAP 9.6; one
// kernel table before): another process's handle of the same number is another
// file. What a process leaves open is closed when it ends. Ring-3 programs use
// the same files through system calls (syscall/abi.hpp).

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "sys/system.hpp"
#include "sys/types.hpp"

namespace valk::sys {

using Handle = int32_t;

enum class FileType : uint8_t {
    kFile,
    kDirectory,
};

// Attributes (ROADMAP 9.5): the flags FAT keeps per entry. They are not
// Unix permissions: no file system here has owners or mode bits. A
// read-only entry cannot be written, truncated or removed, but can be
// renamed, and set_attributes() can clear the flag.
inline constexpr uint32_t kAttrReadOnly = 1u << 0;
inline constexpr uint32_t kAttrHidden = 1u << 1;
inline constexpr uint32_t kAttrSystem = 1u << 2;
inline constexpr uint32_t kAttrArchive = 1u << 3;  // changed since last backed up

struct FileStat {
    FileType m_type = FileType::kFile;
    uint64_t m_size = 0;  // bytes for a file, entries for a directory
    uint64_t m_id = 0;    // unique per file system node
    // ROADMAP 9.5.
    uint32_t m_attributes = 0;  // kAttr...
    bool m_has_times = false;   // the file system keeps times (FAT32; ramfs does not)
    DateTime m_created;         // m_year 0: not kept for this entry
    DateTime m_modified;
    DateTime m_accessed;        // the date only (FAT)
    bool m_read_only = false;   // the file system holding it is mounted read-only
    char m_fs_type[8] = {};     // "ramfs", "fat32"
    // A file system is mounted on it or below it, "/" included (ROADMAP 9.6):
    // a recursive removal must stop here.
    bool m_holds_mount = false;
};

struct DirEntry {
    char m_name[kMaxName + 1] = {};
    FileType m_type = FileType::kFile;
    uint64_t m_size = 0;
};

// open() flags, combined with |.
inline constexpr uint32_t kOpenRead = 1u << 0;
inline constexpr uint32_t kOpenWrite = 1u << 1;
inline constexpr uint32_t kOpenCreate = 1u << 2;    // create the file if missing
inline constexpr uint32_t kOpenTruncate = 1u << 3;  // empty the file first
inline constexpr uint32_t kOpenAppend = 1u << 4;    // every write goes at the end

// Opens a file or a directory (a directory only for reading, to list it).
[[nodiscard]] Status open(lib::StringView path, uint32_t flags, Handle& out);
[[nodiscard]] Status close(Handle handle);

// Reads from the handle's position and advances it; `count` is 0 at the end.
[[nodiscard]] Status read(Handle handle, lib::Span<char> buffer, size_t& count);

// Writes at the handle's position (at the end with kOpenAppend) and advances it.
[[nodiscard]] Status write(Handle handle, lib::StringView data, size_t& count);

// The directory's entry `index` (0 first), in name order. kNotFound past the
// last one.
[[nodiscard]] Status read_dir(Handle handle, size_t index, DirEntry& out);

[[nodiscard]] Status stat(lib::StringView path, FileStat& out);

// Creates a directory, or an empty file. The parent must exist.
[[nodiscard]] Status make_directory(lib::StringView path);
[[nodiscard]] Status create_file(lib::StringView path);

// The calling process's current directory, which relative paths start from: its
// parent's when it was started, "/" for the first (ROADMAP 9.8). As long as a
// process is in a directory, it cannot be removed, moved or unmounted.
[[nodiscard]] Status change_directory(lib::StringView path);
[[nodiscard]] Status current_directory(lib::Span<char> buffer, size_t& length);

// ---- Standard streams and pipes (ROADMAP 9.8) -----------------------------------------
//
// What a process prints goes to its output: the console, a file or a pipe; a
// program's read() of the keyboard comes from its input. Programs inherit both
// from the process that starts them: the shell's `>`, `>>`, `<` and `|`.

enum class Stream : uint8_t {
    kInput,
    kOutput,
};

// The handle that stands for the keyboard and the console.
inline constexpr Handle kConsole = -1;

// A pipe: two new handles of the calling process, one to read from it and one to
// write to it. read() waits for data and returns 0 once no writer is left;
// write() waits for room and fails with kBrokenPipe once no reader is.
// kTooManyHandles without two free handles or a free pipe.
[[nodiscard]] Status make_pipe(Handle& read_end, Handle& write_end);

// Whether the calling process's `handle` is a pipe end: read() and write() on it
// may wait, so callers must not hold the VFS lock (the system calls).
[[nodiscard]] bool is_pipe(Handle handle);

// Makes the open file or pipe end `handle` the calling process's input or output,
// or the keyboard or the console again with kConsole. The stream is independent
// of the handle, which may be closed. An output to a file always adds at its end.
[[nodiscard]] Status redirect(Stream stream, Handle handle);
[[nodiscard]] bool is_redirected(Stream stream);

// Writes to the calling process's output, the console, a file or a pipe.
// (sys::write() and sys::print() use it too, but drop the errors.)
[[nodiscard]] Status write_output(lib::StringView data, size_t& count);

// Reads one line, or as much of it as `buffer` holds, from its redirected input;
// kBadHandle if that is the keyboard. `count` 0 is the end.
[[nodiscard]] Status read_input(lib::Span<char> buffer, size_t& count);

// ---- Disk file systems (ROADMAP 9.4) ------------------------------------------------
//
// FAT32 volumes on block devices (sys/storage.hpp names them: ata0p1) are
// mounted on directories of the one tree; paths below a mount point lead
// into the volume. At boot every FAT32 volume found is mounted on
// /mnt/<device>.

// Removes a file or an empty directory. kBusy for a mount point, the root,
// an open file, or the current directory or one above it; kNotEmpty.
[[nodiscard]] Status remove(lib::StringView path);

// Cuts a file to `length` bytes, at most its size (kInvalidArgument otherwise).
[[nodiscard]] Status truncate(lib::StringView path, uint64_t length);

inline constexpr uint32_t kMountReadOnly = 1u << 0;

// Mounts the file system on the block device `device` on the directory
// `path`, which is created (with its parents) if it does not exist.
// kNotFound (no such device), kUnsupported (no file system the kernel
// recognizes: FAT32 only), kBusy (the device is mounted already, or `path`
// is a mount point), kIoError, kCorrupt.
[[nodiscard]] Status mount(lib::StringView device, lib::StringView path, uint32_t flags);

// Unmounts the file system mounted on `path`, after writing everything
// out. kNotFound if `path` is not a mount point; kBusy while one of its files
// is open, the current directory is inside it, or another is mounted in it.
[[nodiscard]] Status unmount(lib::StringView path);

struct MountInfo {
    char m_path[kMaxPath + 1] = {};
    char m_type[8] = {};     // "ramfs", "fat32"
    char m_device[16] = {};  // empty for the root ramfs
    char m_label[12] = {};
    bool m_read_only = false;
    bool m_has_capacity = false;  // a disk volume: the sizes below are known
    uint32_t m_block_size = 0;    // bytes per cluster
    uint64_t m_total_bytes = 0;
    uint64_t m_free_bytes = 0;
    uint64_t m_used_bytes = 0;    // for the ramfs: its file contents
};

// Mount `index`: 0 is the root ramfs, then the mount points in the order
// they were made. kNotFound past the last.
[[nodiscard]] Status mount_info(size_t index, MountInfo& out);

// ---- ROADMAP 9.5 -------------------------------------------------------------------

// Renames or moves `from` to `to` (a file or a directory, with everything in
// it). `to` must not exist; its directory must. kCrossDevice between two
// mounted file systems, kInvalidArgument for a directory moved into itself,
// kBusy for a mount point and for the current directory or one above it,
// kExists, kReadOnly. Open handles stay valid.
[[nodiscard]] Status rename(lib::StringView from, lib::StringView to);

// Replaces the attributes of the entry at `path` (kAttr...). kUnsupported
// where the file system keeps none (ramfs, a FAT32 volume's root).
[[nodiscard]] Status set_attributes(lib::StringView path, uint32_t attributes);

// Writes out every mounted file system's cached changes and flushes the
// devices; with kSyncInvalidate, also drops their sector caches, so that
// the next access reads the disks again.
inline constexpr uint32_t kSyncInvalidate = 1u << 0;
[[nodiscard]] Status sync(uint32_t flags);

}  // namespace valk::sys
