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

}  // namespace valk::ulib
