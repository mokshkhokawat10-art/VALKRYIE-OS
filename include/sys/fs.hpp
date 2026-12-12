#pragma once

// File services (ROADMAP 5.1, 5.5): the VFS seen through handles and paths.
//
// Paths are absolute ("/etc/motd") or relative to the current directory; "."
// and ".." work as usual, repeated slashes count as one. Handles are small
// integers into one kernel table (per-process tables are P2).

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "sys/types.hpp"

namespace valk::sys {

using Handle = int32_t;

enum class FileType : uint8_t {
    kFile,
    kDirectory,
};

struct FileStat {
    FileType m_type = FileType::kFile;
    uint64_t m_size = 0;  // bytes for a file, entries for a directory
    uint64_t m_id = 0;    // unique per file system node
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

// The current directory, which relative paths start from: "/" at first.
[[nodiscard]] Status change_directory(lib::StringView path);
[[nodiscard]] Status current_directory(lib::Span<char> buffer, size_t& length);

}  // namespace valk::sys
