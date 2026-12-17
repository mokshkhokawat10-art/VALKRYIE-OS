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
// Paths are NUL-terminated and absolute. A descriptor belongs to the process;
// each open() gives one of its own, with its own position, which read() and
// write() move. The process's end closes what it left open.

#include <stddef.h>
#include <stdint.h>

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

}  // namespace valk::ulib
