// The system calls on directories, pipes and standard streams (ROADMAP 9.8,
// syscall/abi.hpp): change_directory, current_directory, read_directory,
// make_directory, remove, rename, pipe and set_stream. Like file_calls.cpp they
// check and copy what comes from user memory, then call the file services
// (sys/fs.hpp), whose rules (mounts, open files, current directories, read-only
// volumes) apply to programs as to the shell. Paths are copied to the kernel
// stack (two of kMaxPathLength + 1 bytes at most), never used in user memory.

#include <stddef.h>
#include <stdint.h>

#include "calls.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "memory/address.hpp"
#include "memory/address_space.hpp"
#include "memory/user_access.hpp"
#include "memory/vmm.hpp"
#include "process/process_manager.hpp"
#include "sys/fs.hpp"
#include "syscall/abi.hpp"

namespace valk::syscall::calls {

namespace {

static_assert(kMaxNameLength == sys::kMaxName, "a directory entry's name fits a DirRecord");
static_assert(kStreamInput == static_cast<uint64_t>(sys::Stream::kInput) &&
                  kStreamOutput == static_cast<uint64_t>(sys::Stream::kOutput),
              "the ABI's stream numbers are the services'");

// A descriptor argument as a handle: kErrorBadDescriptor outside the open range.
[[nodiscard]] int64_t handle_of(uint64_t descriptor, sys::Handle& handle) {
    if (descriptor < kFirstDescriptor || descriptor >= kFirstDescriptor + kMaxOpenFiles) {
        return kErrorBadDescriptor;
    }
    handle = static_cast<sys::Handle>(descriptor);
    return 0;
}

[[nodiscard]] int64_t copy_record_to_user(uint64_t address, const void* record, size_t size) {
    const lib::Span<const uint8_t> bytes{static_cast<const uint8_t*>(record), size};
    if (vmm::copy_to_user(proc::current_address_space(),
                          mm::VirtAddr{static_cast<uintptr_t>(address)},
                          bytes) != vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    return 0;
}

[[nodiscard]] int64_t result_of(sys::Status status) {
    return status == sys::Status::kOk ? 0 : error_of(status);
}

}  // namespace

int64_t change_directory(const Arguments& args) {
    char buffer[kMaxPathLength + 1];
    lib::StringView path;
    if (const int64_t error = copy_path(args[0], buffer, path); error != 0) {
        return error;
    }
    return result_of(sys::change_directory(path));
}

int64_t current_directory(const Arguments& args) {
    char here[kMaxPathLength + 1];
    size_t length = 0;
    if (const sys::Status status = sys::current_directory(here, length);
        status != sys::Status::kOk) {
        return error_of(status);
    }
    if (args[1] < length + 1) {
        return kErrorNameTooLong;
    }
    here[length] = '\0';
    if (const int64_t error = copy_record_to_user(args[0], here, length + 1); error != 0) {
        return error;
    }
    return static_cast<int64_t>(length);
}

int64_t read_directory(const Arguments& args) {
    if (args[3] < sizeof(DirRecord)) {
        return kErrorInvalidArgument;
    }
    sys::Handle handle = 0;
    if (const int64_t error = handle_of(args[0], handle); error != 0) {
        return error;
    }
    sys::DirEntry entry;
    const sys::Status status = sys::read_dir(handle, static_cast<size_t>(args[1]), entry);
    if (status == sys::Status::kNotFound) {
        return 0;  // past the last entry
    }
    if (status != sys::Status::kOk) {
        return error_of(status);
    }
    DirRecord record{};
    record.m_size = entry.m_size;
    record.m_type = static_cast<uint8_t>(entry.m_type == sys::FileType::kDirectory
                                             ? FileType::kDirectory
                                             : FileType::kFile);
    sys::copy_string(lib::StringView{entry.m_name}, record.m_name);
    if (const int64_t error = copy_record_to_user(args[2], &record, sizeof(record)); error != 0) {
        return error;
    }
    return static_cast<int64_t>(sizeof(record));
}

int64_t make_directory(const Arguments& args) {
    char buffer[kMaxPathLength + 1];
    lib::StringView path;
    if (const int64_t error = copy_path(args[0], buffer, path); error != 0) {
        return error;
    }
    return result_of(sys::make_directory(path));
}

int64_t remove(const Arguments& args) {
    char buffer[kMaxPathLength + 1];
    lib::StringView path;
    if (const int64_t error = copy_path(args[0], buffer, path); error != 0) {
        return error;
    }
    return result_of(sys::remove(path));
}

int64_t rename(const Arguments& args) {
    char from_buffer[kMaxPathLength + 1];
    char to_buffer[kMaxPathLength + 1];
    lib::StringView from;
    lib::StringView to;
    if (const int64_t error = copy_path(args[0], from_buffer, from); error != 0) {
        return error;
    }
    if (const int64_t error = copy_path(args[1], to_buffer, to); error != 0) {
        return error;
    }
    return result_of(sys::rename(from, to));
}

int64_t pipe(const Arguments& args) {
    if (args[1] < sizeof(PipeRecord)) {
        return kErrorInvalidArgument;
    }
    const vmm::AddressSpace& space = proc::current_address_space();
    const mm::VirtAddr buffer{static_cast<uintptr_t>(args[0])};
    // Before the pipe exists: a bad buffer leaves no descriptors behind.
    if (vmm::check_user_range(space, buffer, sizeof(PipeRecord), vmm::kUserAccessWrite) !=
        vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    sys::Handle read_end = 0;
    sys::Handle write_end = 0;
    if (const sys::Status status = sys::make_pipe(read_end, write_end);
        status != sys::Status::kOk) {
        return error_of(status);
    }
    PipeRecord record{};
    record.m_read = static_cast<uint64_t>(read_end);
    record.m_write = static_cast<uint64_t>(write_end);
    if (const int64_t error = copy_record_to_user(args[0], &record, sizeof(record)); error != 0) {
        static_cast<void>(sys::close(read_end));
        static_cast<void>(sys::close(write_end));
        return error;
    }
    return 0;
}

int64_t set_stream(const Arguments& args) {
    if (args[0] != kStreamInput && args[0] != kStreamOutput) {
        return kErrorInvalidArgument;
    }
    const auto stream = static_cast<sys::Stream>(args[0]);
    sys::Handle handle = sys::kConsole;
    if (args[1] >= kFirstDescriptor) {
        if (const int64_t error = handle_of(args[1], handle); error != 0) {
            return error;
        }
    }
    return result_of(sys::redirect(stream, handle));
}

}  // namespace valk::syscall::calls
