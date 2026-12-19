#pragma once

// Files for applications (ROADMAP 9.6, ARCHITECTURE.md §9): open(), read(),
// close() and stat(); write() is in user/unistd.hpp, for files and the console
// alike.
//
//     const ulib::Result<ulib::FileDescriptor> file =
//         ulib::open("/mnt/ata0p1/notes.txt", ulib::kOpenWrite | ulib::kOpenCreate);
//     if (!file.ok()) { ... file.error() ... }
//     ... ulib::write(file.value(), "a line\n") ...
//     ... ulib::close(file.value()) ...
//
// Paths are NUL-terminated, absolute or relative to the current directory
// (ROADMAP 9.8). A descriptor belongs to the process; each open() gives one of
// its own, with its own position, which read() and write() move. The process's
// end closes what it left open.
//
// ROADMAP 9.8 adds directories (change_directory(), current_directory(),
// read_directory(), make_directory(), remove(), rename()), pipes (pipe()) and
// the standard streams (set_stream()): what a program reads with read_line()
// and prints with print() can be a file or a pipe, as its parent chose, and a
// program can choose them for the children it starts.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "syscall/abi.hpp"
#include "user/result.hpp"
#include "user/unistd.hpp"

namespace valk::ulib {

// open() flags, combined with |.
using syscall::kOpenAppend;
using syscall::kOpenCreate;
using syscall::kOpenRead;
using syscall::kOpenTruncate;
using syscall::kOpenWrite;

// open(path, flags): a descriptor for the file at `path`. kNotFound without
// kOpenCreate; kIsDirectory for writing to a directory; kReadOnly and
// kNotPermitted (a read-only file) for writing; kTooManyFiles;
// kInvalidArgument for a relative path or flags that make no sense.
[[nodiscard]] Result<FileDescriptor> open(const char* path, uint64_t flags);

// read(descriptor, buffer, length): up to `length` bytes, at most
// syscall::kMaxReadLength, into `buffer`. The number of bytes read: 0 at the
// end of the file. kBadAddress when `buffer` is not all writable memory of this
// program. Descriptor syscall::kChannelInput is the keyboard: read_line()
// (user/input.hpp) is made for it.
[[nodiscard]] Result<size_t> read(FileDescriptor descriptor, void* buffer, size_t length);

// close(descriptor): the descriptor is free again. What was written is on the
// disk already.
[[nodiscard]] Result<Done> close(FileDescriptor descriptor);

// What stat() tells about a file or directory, converted from the kernel's
// FileRecord.
struct FileInfo {
    uint64_t m_size = 0;  // bytes of a file, entries of a directory
    uint64_t m_id = 0;    // unique in its file system while it is mounted
    bool m_directory = false;
    bool m_read_only = false;   // on a read-only mount
    uint32_t m_attributes = 0;  // syscall::kAttribute...
    syscall::FileTime m_created{};  // m_year 0: not kept
    syscall::FileTime m_modified{};
    syscall::FileTime m_accessed{};  // FAT: the date only
    char m_file_system[sizeof(syscall::FileRecord::m_file_system) + 1] = {};

    [[nodiscard]] constexpr lib::StringView file_system() const {
        return lib::StringView{m_file_system};
    }
};

[[nodiscard]] constexpr FileInfo to_file_info(const syscall::FileRecord& record) {
    FileInfo info;
    info.m_size = record.m_size;
    info.m_id = record.m_id;
    info.m_directory =
        record.m_type == static_cast<uint8_t>(syscall::FileType::kDirectory);
    info.m_read_only = record.m_read_only != 0;
    info.m_attributes = record.m_attributes;
    info.m_created = record.m_created;
    info.m_modified = record.m_modified;
    info.m_accessed = record.m_accessed;
    for (size_t i = 0; i < sizeof(record.m_file_system) && record.m_file_system[i] != '\0'; ++i) {
        info.m_file_system[i] = record.m_file_system[i];
    }
    return info;
}

// stat(path): the file or directory at `path`.
[[nodiscard]] Result<FileInfo> stat(const char* path);

// ---- ROADMAP 9.8 -----------------------------------------------------------------

// change_directory(path): the directory relative paths start from, in this
// process and the programs it starts from now on.
[[nodiscard]] Result<Done> change_directory(const char* path);

// current_directory(buffer): the current directory, absolute, NUL-terminated in
// `buffer`; its length. kNameTooLong if `buffer` is too small (256 bytes suffice).
[[nodiscard]] Result<size_t> current_directory(lib::Span<char> buffer);

// One entry of a directory.
struct DirEntry {
    char m_name[syscall::kMaxNameLength + 1] = {};
    uint64_t m_size = 0;  // bytes of a file, entries of a directory
    bool m_directory = false;

    [[nodiscard]] constexpr lib::StringView name() const { return lib::StringView{m_name}; }
};

// read_directory(descriptor, index, entry): entry `index` (0 first) of the
// directory open on `descriptor` (open(path, kOpenRead)). True with `entry`
// filled, false past the last one.
[[nodiscard]] Result<bool> read_directory(FileDescriptor descriptor, uint64_t index,
                                          DirEntry& entry);

// make_directory(path), remove(path) (a file or an empty directory),
// rename(from, to): as the shell's mkdir, rm and mv.
[[nodiscard]] Result<Done> make_directory(const char* path);
[[nodiscard]] Result<Done> remove(const char* path);
[[nodiscard]] Result<Done> rename(const char* from, const char* to);

// pipe(): a new pipe, as two descriptors of this process.
struct Pipe {
    FileDescriptor m_read = 0;
    FileDescriptor m_write = 0;
};
[[nodiscard]] Result<Pipe> pipe();

// set_stream(stream, descriptor): this process's standard input or output from
// now on, and that of the programs it starts: the open `descriptor`, or with
// kDefaultStream the keyboard or the console again.
enum class StandardStream : uint64_t {
    kInput = syscall::kStreamInput,
    kOutput = syscall::kStreamOutput,
};
inline constexpr FileDescriptor kDefaultStream = 0;
[[nodiscard]] Result<Done> set_stream(StandardStream stream, FileDescriptor descriptor);

}  // namespace valk::ulib
