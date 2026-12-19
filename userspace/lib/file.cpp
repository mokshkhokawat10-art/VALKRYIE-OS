// Files (ROADMAP 9.6, user/file.hpp).

#include "user/file.hpp"

#include <stddef.h>
#include <stdint.h>

#include "syscall/abi.hpp"
#include "user/result.hpp"
#include "user/syscall.hpp"
#include "user/unistd.hpp"

namespace valk::ulib {

Result<FileDescriptor> open(const char* path, uint64_t flags) {
    return to_result(
        raw_syscall(syscall::Number::kOpen, reinterpret_cast<uintptr_t>(path), flags));
}

Result<size_t> read(FileDescriptor descriptor, void* buffer, size_t length) {
    const int64_t raw = raw_syscall(syscall::Number::kRead, descriptor,
                                    reinterpret_cast<uintptr_t>(buffer), length);
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    return static_cast<size_t>(raw);
}

Result<Done> close(FileDescriptor descriptor) {
    const int64_t raw = raw_syscall(syscall::Number::kClose, descriptor);
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    return Done{};
}

Result<FileInfo> stat(const char* path) {
    // Filled by the kernel, as in get_process_info().
    syscall::FileRecord record{};
    const int64_t raw =
        raw_syscall(syscall::Number::kStat, reinterpret_cast<uintptr_t>(path),
                    reinterpret_cast<uintptr_t>(&record), sizeof(record));
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    if (static_cast<uint64_t>(raw) != sizeof(record)) {
        return Error::kBadResult;
    }
    return to_file_info(record);
}

// ---- ROADMAP 9.8 -----------------------------------------------------------------

namespace {

[[nodiscard]] Result<Done> done_or_error(int64_t raw) {
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    return Done{};
}

[[nodiscard]] uintptr_t address_of(const void* pointer) {
    return reinterpret_cast<uintptr_t>(pointer);
}

}  // namespace

Result<Done> change_directory(const char* path) {
    return done_or_error(raw_syscall(syscall::Number::kChangeDirectory, address_of(path)));
}

Result<size_t> current_directory(lib::Span<char> buffer) {
    const int64_t raw = raw_syscall(syscall::Number::kCurrentDirectory,
                                    address_of(buffer.data()), buffer.size());
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    return static_cast<size_t>(raw);
}

Result<bool> read_directory(FileDescriptor descriptor, uint64_t index, DirEntry& entry) {
    syscall::DirRecord record{};
    const int64_t raw = raw_syscall(syscall::Number::kReadDirectory, descriptor, index,
                                    address_of(&record), sizeof(record));
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    if (raw == 0) {
        return false;
    }
    if (static_cast<uint64_t>(raw) != sizeof(record)) {
        return Error::kBadResult;
    }
    entry = DirEntry{};
    size_t length = 0;
    while (length < syscall::kMaxNameLength && record.m_name[length] != '\0') {
        entry.m_name[length] = record.m_name[length];
        ++length;
    }
    entry.m_name[length] = '\0';
    entry.m_size = record.m_size;
    entry.m_directory = record.m_type == static_cast<uint8_t>(syscall::FileType::kDirectory);
    return true;
}

Result<Done> make_directory(const char* path) {
    return done_or_error(raw_syscall(syscall::Number::kMakeDirectory, address_of(path)));
}

Result<Done> remove(const char* path) {
    return done_or_error(raw_syscall(syscall::Number::kRemove, address_of(path)));
}

Result<Done> rename(const char* from, const char* to) {
    return done_or_error(
        raw_syscall(syscall::Number::kRename, address_of(from), address_of(to)));
}

Result<Pipe> pipe() {
    syscall::PipeRecord record{};
    const int64_t raw =
        raw_syscall(syscall::Number::kPipe, address_of(&record), sizeof(record));
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    return Pipe{record.m_read, record.m_write};
}

Result<Done> set_stream(StandardStream stream, FileDescriptor descriptor) {
    return done_or_error(
        raw_syscall(syscall::Number::kSetStream, static_cast<uint64_t>(stream), descriptor));
}

}  // namespace valk::ulib
