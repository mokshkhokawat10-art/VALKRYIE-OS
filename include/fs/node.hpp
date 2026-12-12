#pragma once

// The VFS node interface (ROADMAP 5.5, ARCHITECTURE.md §8): what every file
// system implements for its files and directories. ramfs is the only one so
// far. Nodes live as long as their file system; there is no unlink yet.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::fs {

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
    kInvalidOffset,  // a write that would leave a hole
    kNoMemory,
    kNotMounted,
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
    // Empties the file.
    [[nodiscard]] virtual Status truncate() = 0;

    // The entry called `name`.
    [[nodiscard]] virtual Status lookup(lib::StringView name, Node*& out) = 0;
    // Entry `index` in name order; kNotFound past the last.
    [[nodiscard]] virtual Status child_at(size_t index, Node*& out) = 0;
    // A new, empty file or directory called `name`.
    [[nodiscard]] virtual Status create(lib::StringView name, NodeType type, Node*& out) = 0;

protected:
    constexpr Node() = default;
    // Not virtual: nodes are never deleted through a Node pointer.
    ~Node() = default;
};

}  // namespace valk::fs
