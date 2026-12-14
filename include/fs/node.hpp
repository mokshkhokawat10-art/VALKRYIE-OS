#pragma once

// The VFS node interface (ROADMAP 5.5, ARCHITECTURE.md §8): what every file
// system implements for its files and directories: ramfs (5.5) and FAT32
// (9.4). A ramfs node lives as long as the kernel; a disk file system's
// nodes live until it is unmounted (fs/filesystem.hpp). Callers hold the VFS
// lock (fs/vfs.hpp) while they use a node.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::fs {

class FileSystem;

enum class NodeType : uint8_t {
    kFile,
    kDirectory,
};

enum class Status : uint8_t {
    kOk,
    kNotFound,
    kNotDirectory,
    kIsDirectory,
    kExists,
    kInvalidName,    // empty, ".", "..", or a character that is not allowed
    kInvalidPath,    // not absolute and normalized (path.hpp)
    kNameTooLong,
    kPathTooLong,
    kInvalidOffset,  // a write that would leave a hole, a truncation that would grow
    kNoMemory,
    kNotMounted,
    // ROADMAP 9.4: disk file systems and mount points.
    kIoError,        // the device failed a request
    kNoSpace,        // no free cluster (or directory slot) is left
    kNotEmpty,       // removing a directory that has entries
    kReadOnly,       // a change on a read-only mount or device
    kBusy,           // a mount point, an open file, a file system in use
    kCorrupt,        // on-disk structures that break the format's rules
    kNotSupported,   // an operation or format this file system does not have
    kFileTooLarge,   // beyond the format's largest file
};

[[nodiscard]] constexpr lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kNotFound:
        return "not found";
    case Status::kNotDirectory:
        return "not a directory";
    case Status::kIsDirectory:
        return "is a directory";
    case Status::kExists:
        return "already exists";
    case Status::kInvalidName:
        return "invalid name";
    case Status::kInvalidPath:
        return "invalid path";
    case Status::kNameTooLong:
        return "name too long";
    case Status::kPathTooLong:
        return "path too long";
    case Status::kInvalidOffset:
        return "offset beyond the end of the file";
    case Status::kNoMemory:
        return "out of memory";
    case Status::kNotMounted:
        return "no file system mounted";
    case Status::kIoError:
        return "I/O error";
    case Status::kNoSpace:
        return "no space left on the volume";
    case Status::kNotEmpty:
        return "directory not empty";
    case Status::kReadOnly:
        return "read-only file system";
    case Status::kBusy:
        return "in use";
    case Status::kCorrupt:
        return "file system corrupted";
    case Status::kNotSupported:
        return "not supported";
    case Status::kFileTooLarge:
        return "file too large";
    }
    return "unknown status";
}

// A file or a directory. File operations on a directory return kIsDirectory,
// directory operations on a file kNotDirectory.
class Node {
public:
    Node(const Node&) = delete;
    Node& operator=(const Node&) = delete;

    [[nodiscard]] virtual NodeType type() const = 0;
    // The name in its parent directory; empty for a root.
    [[nodiscard]] virtual lib::StringView name() const = 0;
    // A file's size in bytes; a directory's number of entries.
    [[nodiscard]] virtual uint64_t size() const = 0;
    // Unique among the nodes of its file system.
    [[nodiscard]] virtual uint64_t id() const = 0;

    // Copies bytes from `offset` into `out`; `count` is 0 at or past the end.
    [[nodiscard]] virtual Status read(uint64_t offset, lib::Span<char> out, size_t& count) = 0;
    // Writes `data` at `offset` (at most the current size), growing the file.
    [[nodiscard]] virtual Status write(uint64_t offset, lib::StringView data, size_t& count) = 0;
    // Cuts the file to `length` bytes, at most its size (kInvalidOffset
    // otherwise); 0 empties it. ROADMAP 9.4 (before: emptying only).
    [[nodiscard]] virtual Status truncate(uint64_t length) = 0;

    // The entry called `name`.
    [[nodiscard]] virtual Status lookup(lib::StringView name, Node*& out) = 0;
    // Entry `index`: in name order (ramfs) or in directory order (FAT32);
    // kNotFound past the last.
    [[nodiscard]] virtual Status child_at(size_t index, Node*& out) = 0;
    // A new, empty file or directory called `name`.
    [[nodiscard]] virtual Status create(lib::StringView name, NodeType type, Node*& out) = 0;
    // Removes the entry called `name`: a file, or an empty directory
    // (kNotEmpty otherwise). The VFS refuses mount points first (kBusy).
    // ROADMAP 9.4.
    [[nodiscard]] virtual Status remove(lib::StringView name) = 0;

    // The mounted file system the node belongs to (fs/filesystem.hpp), or
    // nullptr for the root ramfs. ROADMAP 9.4.
    [[nodiscard]] virtual FileSystem* file_system() const { return nullptr; }

protected:
    constexpr Node() = default;
    // Not virtual: nodes are never deleted through a Node pointer.
    ~Node() = default;
};

}  // namespace valk::fs
