#pragma once

// The VFS node interface (ROADMAP 5.5, ARCHITECTURE.md §8): what every file
// system implements for its files and directories: ramfs (5.5) and FAT32
// (9.4). A ramfs node lives as long as the kernel; a disk file system's
// nodes live until it is unmounted (fs/filesystem.hpp). Callers hold the VFS
// lock (fs/vfs.hpp) while they use a node. Since 9.5 a node also has
// metadata (attributes, timestamps) and directories rename and move entries.

#include <stddef.h>
#include <stdint.h>

#include "drivers/rtc.hpp"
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
    // ROADMAP 9.5: rename, move and access control.
    kCrossDevice,    // a rename between two file systems
    kInvalidMove,    // a directory moved into itself or below itself
    kPermissionDenied,  // the entry's own attributes forbid it (FAT's read-only bit)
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
    case Status::kCrossDevice:
        return "cannot move between file systems";
    case Status::kInvalidMove:
        return "cannot move a directory into itself";
    case Status::kPermissionDenied:
        return "permission denied";
    }
    return "unknown status";
}

// Attributes (ROADMAP 9.5): the per-entry flags a file system keeps. They
// are FAT's own, not Unix permissions: FAT has no owners, groups or mode
// bits, and VALKRYIE does not invent them. kAttributeReadOnly is the one
// that restricts anything (fs/access.hpp).
inline constexpr uint32_t kAttributeReadOnly = 1u << 0;
inline constexpr uint32_t kAttributeHidden = 1u << 1;
inline constexpr uint32_t kAttributeSystem = 1u << 2;
inline constexpr uint32_t kAttributeArchive = 1u << 3;
inline constexpr uint32_t kSettableAttributes =
    kAttributeReadOnly | kAttributeHidden | kAttributeSystem | kAttributeArchive;

// A date and time as the clock and FAT keep them; m_year 0 means the file
// system keeps no such time.
using DateTime = drivers::rtc::DateTime;

// What metadata() reports (ROADMAP 9.5).
struct Metadata {
    NodeType m_type = NodeType::kFile;
    uint64_t m_size = 0;  // bytes for a file, entries for a directory
    uint64_t m_id = 0;
    uint32_t m_attributes = 0;  // kAttribute...
    DateTime m_created;
    DateTime m_modified;
    DateTime m_accessed;  // FAT keeps the date only
};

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

    // Moves the entry called `name` into the directory `new_parent` (this one
    // for a plain rename) as `new_name`. The node keeps its identity, so open
    // handles stay valid. kExists if `new_name` is taken by another entry,
    // kCrossDevice if `new_parent` belongs to another file system. The VFS
    // refuses moves into the moved directory itself first. ROADMAP 9.5.
    [[nodiscard]] virtual Status rename(lib::StringView name, Node& new_parent,
                                        lib::StringView new_name) = 0;

    // The mounted file system the node belongs to (fs/filesystem.hpp), or
    // nullptr for the root ramfs. ROADMAP 9.4.
    [[nodiscard]] virtual FileSystem* file_system() const { return nullptr; }

    // The entry's attributes (kAttribute...); none by default. ROADMAP 9.5.
    [[nodiscard]] virtual uint32_t attributes() const { return 0; }
    // Type, size, id, attributes and, where the file system keeps them, the
    // times. ROADMAP 9.5.
    [[nodiscard]] virtual Status metadata(Metadata& out) const {
        out = Metadata{};
        out.m_type = type();
        out.m_size = size();
        out.m_id = id();
        out.m_attributes = attributes();
        return Status::kOk;
    }
    // Replaces the settable attributes (kSettableAttributes). kNotSupported
    // where the file system keeps none. ROADMAP 9.5.
    [[nodiscard]] virtual Status set_attributes(uint32_t attributes) {
        static_cast<void>(attributes);
        return Status::kNotSupported;
    }

protected:
    constexpr Node() = default;
    // Not virtual: nodes are never deleted through a Node pointer.
    ~Node() = default;
};

}  // namespace valk::fs
