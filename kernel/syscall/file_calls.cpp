// The system calls on files (ROADMAP 9.6, syscall/abi.hpp): open, read, write,
// close and stat for ring-3 programs. They check and copy what comes from user
// memory and then call the file services (sys/fs.hpp), which the shell uses
// too: descriptors, access rules, mounts and file systems are theirs.
//
// Paths and file data pass through the two static buffers below, never from a
// user pointer straight into a file system: an object of their size has no
// place on a kernel stack, and memory from the heap would be lost if the
// process were ended in between. The VFS lock, held from the copy on, protects
// them; a process that is terminated meanwhile ends when its call releases it
// (fs::VfsGuard).

#include <stddef.h>
#include <stdint.h>

#include "calls.hpp"
#include "fs/vfs.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "memory/address.hpp"
#include "memory/address_space.hpp"
#include "memory/user_access.hpp"
#include "memory/vmm.hpp"
#include "process/process_manager.hpp"
#include "syscall/abi.hpp"
#include "sys/fs.hpp"

namespace valk::syscall::calls {

namespace {

static_assert(kMaxPathLength == sys::kMaxPath, "a program's paths may be as long as the VFS's");
static_assert(kOpenRead == sys::kOpenRead && kOpenWrite == sys::kOpenWrite &&
                  kOpenCreate == sys::kOpenCreate && kOpenTruncate == sys::kOpenTruncate &&
                  kOpenAppend == sys::kOpenAppend,
              "the ABI's open() flags are the service API's");
static_assert(kAttributeReadOnly == sys::kAttrReadOnly && kAttributeHidden == sys::kAttrHidden &&
                  kAttributeSystem == sys::kAttrSystem && kAttributeArchive == sys::kAttrArchive,
              "the ABI's attribute bits are the service API's");

constexpr uint64_t kNeedWrite = kOpenCreate | kOpenTruncate | kOpenAppend;
constexpr uint64_t kKnownFlags = kOpenRead | kOpenWrite | kNeedWrite;

constexpr size_t kTransferBytes = kMaxReadLength;
static_assert(kTransferBytes >= kMaxWriteLength, "a call's data fits the transfer buffer");

// Both under the VFS lock only.
constinit uint8_t transfer[kTransferBytes] = {};
constinit char path_buffer[kMaxPathLength + 1] = {};

// A descriptor argument as the services' handle, or the error for one that
// open() never returns. Whether it is open is the service's to say.
[[nodiscard]] int64_t check_descriptor(uint64_t descriptor, sys::Handle& handle) {
    if (descriptor < kFirstDescriptor) {
        return kErrorInvalidArgument;  // a standard channel, which cannot do this
    }
    if (descriptor >= kFirstDescriptor + kMaxOpenFiles) {
        return kErrorBadDescriptor;
    }
    handle = static_cast<sys::Handle>(descriptor);
    return 0;
}

// The caller's path at `address`, copied into path_buffer. Under the VFS lock.
[[nodiscard]] int64_t take_path(uint64_t address, lib::StringView& out) {
    return copy_path(address, path_buffer, out);
}

// Bytes moved per step to and from a pipe or a redirected stream: on the kernel
// stack, since such a call may wait without the VFS lock that guards `transfer`.
constexpr size_t kStreamChunk = 256;

[[nodiscard]] FileTime to_record(const sys::DateTime& time) {
    FileTime out{};
    out.m_year = time.m_year;
    out.m_month = time.m_month;
    out.m_day = time.m_day;
    out.m_hour = time.m_hour;
    out.m_minute = time.m_minute;
    out.m_second = time.m_second;
    return out;
}

// read() of a pipe end: as much as one step holds, waiting for the first byte.
[[nodiscard]] int64_t read_pipe(sys::Handle handle, mm::VirtAddr buffer, size_t length) {
    const vmm::AddressSpace& space = proc::current_address_space();
    if (vmm::check_user_range(space, buffer, length, vmm::kUserAccessWrite) != vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    char chunk[kStreamChunk];
    size_t count = 0;
    const size_t wanted = length < sizeof(chunk) ? length : sizeof(chunk);
    if (const sys::Status status = sys::read(handle, lib::Span<char>{chunk, wanted}, count);
        status != sys::Status::kOk) {
        return error_of(status);
    }
    if (vmm::copy_to_user(space, buffer, {reinterpret_cast<const uint8_t*>(chunk), count}) !=
        vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    return static_cast<int64_t>(count);
}

// write() of `length` bytes from the caller's `buffer`, step by step, through
// `put` (a pipe's write or the standard output's). The bytes written; an error
// only if none were.
template <typename Put>
[[nodiscard]] int64_t write_chunks(mm::VirtAddr buffer, size_t length, Put put) {
    const vmm::AddressSpace& space = proc::current_address_space();
    if (vmm::check_user_range(space, buffer, length, 0) != vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    size_t done = 0;
    while (done < length) {
        char chunk[kStreamChunk];
        const size_t size = length - done < sizeof(chunk) ? length - done : sizeof(chunk);
        if (vmm::copy_from_user(space, mm::VirtAddr{buffer.value() + done},
                                {reinterpret_cast<uint8_t*>(chunk), size}) != vmm::Status::kOk) {
            return done > 0 ? static_cast<int64_t>(done) : kErrorBadAddress;
        }
        size_t count = 0;
        const sys::Status status = put(lib::StringView{chunk, size}, count);
        done += count;
        if (status != sys::Status::kOk) {
            return done > 0 ? static_cast<int64_t>(done) : error_of(status);
        }
    }
    return static_cast<int64_t>(done);
}

}  // namespace

int64_t copy_path(uint64_t address, char (&buffer)[kMaxPathLength + 1], lib::StringView& out) {
    size_t length = 0;
    if (vmm::copy_string_from_user(proc::current_address_space(),
                                   mm::VirtAddr{static_cast<uintptr_t>(address)}, buffer,
                                   length) != vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    if (length > kMaxPathLength) {
        return kErrorNameTooLong;
    }
    if (length == 0) {
        return kErrorInvalidArgument;
    }
    // Relative paths start at the caller's current directory (ROADMAP 9.8): the
    // file services resolve them.
    out = lib::StringView{buffer, length};
    return 0;
}

int64_t error_of(sys::Status status) {
    switch (status) {
    case sys::Status::kNotFound:
        return kErrorNotFound;
    case sys::Status::kNotDirectory:
        return kErrorNotDirectory;
    case sys::Status::kIsDirectory:
        return kErrorIsDirectory;
    case sys::Status::kNameTooLong:
        return kErrorNameTooLong;
    case sys::Status::kNoMemory:
        return kErrorNoMemory;
    case sys::Status::kBadHandle:
        return kErrorBadDescriptor;
    case sys::Status::kTooManyHandles:
        return kErrorTooManyFiles;
    case sys::Status::kUnsupported:
    case sys::Status::kNotReady:
        return kErrorNotSupported;
    case sys::Status::kIoError:
        return kErrorIo;
    case sys::Status::kNoSpace:
        return kErrorNoSpace;
    case sys::Status::kReadOnly:
        return kErrorReadOnly;
    case sys::Status::kBusy:
        return kErrorBusy;
    case sys::Status::kCorrupt:
        return kErrorCorrupt;
    case sys::Status::kTooLarge:
        return kErrorFileTooLarge;
    case sys::Status::kPermissionDenied:
        return kErrorNotPermitted;
    case sys::Status::kNotExecutable:
        return kErrorNotExecutable;
    case sys::Status::kTooManyProcesses:
        return kErrorTooManyProcesses;
    case sys::Status::kNotForeground:
        return kErrorNotForeground;
    case sys::Status::kBrokenPipe:
        return kErrorBrokenPipe;
    case sys::Status::kExists:
        return kErrorExists;
    case sys::Status::kNotEmpty:
        return kErrorNotEmpty;
    case sys::Status::kCrossDevice:
        return kErrorCrossDevice;
    case sys::Status::kTimedOut:
        return kErrorTimedOut;
    case sys::Status::kUnreachable:
        return kErrorUnreachable;
    case sys::Status::kRefused:
        return kErrorRefused;
    case sys::Status::kConnectionReset:
        return kErrorReset;
    case sys::Status::kNotConnected:
        return kErrorNotConnected;
    case sys::Status::kAddressInUse:
        return kErrorAddressInUse;
    case sys::Status::kHostNotFound:
        return kErrorHostNotFound;
    case sys::Status::kInvalidArgument:
    case sys::Status::kOk:
        break;
    }
    return kErrorInvalidArgument;
}

int64_t open(const Arguments& args) {
    const uint64_t flags = args[1];
    if ((flags & ~kKnownFlags) != 0 || (flags & (kOpenRead | kOpenWrite)) == 0 ||
        ((flags & kNeedWrite) != 0 && (flags & kOpenWrite) == 0)) {
        return kErrorInvalidArgument;
    }
    const fs::VfsGuard guard;
    lib::StringView path;
    if (const int64_t error = take_path(args[0], path); error != 0) {
        return error;
    }
    sys::Handle handle = 0;
    if (const sys::Status status = sys::open(path, static_cast<uint32_t>(flags), handle);
        status != sys::Status::kOk) {
        return error_of(status);
    }
    return handle;
}

int64_t read(const Arguments& args) {
    if (args[0] == kChannelInput) {
        return sys::is_redirected(sys::Stream::kInput) ? read_stream(args) : read_input(args);
    }
    sys::Handle handle = 0;
    if (const int64_t error = check_descriptor(args[0], handle); error != 0) {
        return error;
    }
    const mm::VirtAddr buffer{static_cast<uintptr_t>(args[1])};
    const size_t length = static_cast<size_t>(args[2] < kMaxReadLength ? args[2] : kMaxReadLength);
    if (sys::is_pipe(handle)) {
        return read_pipe(handle, buffer, length);
    }
    const vmm::AddressSpace& space = proc::current_address_space();
    const fs::VfsGuard guard;
    // The whole buffer first, so that a bad one leaves the position alone.
    if (vmm::check_user_range(space, buffer, length, vmm::kUserAccessWrite) != vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    size_t count = 0;
    const sys::Status status =
        sys::read(handle, lib::Span<char>{reinterpret_cast<char*>(transfer), length}, count);
    if (status != sys::Status::kOk && count == 0) {
        return error_of(status);  // after some bytes, the next call reports it
    }
    if (vmm::copy_to_user(space, buffer, lib::Span<const uint8_t>{transfer, count}) !=
        vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    return static_cast<int64_t>(count);
}

int64_t write_file(const Arguments& args) {
    sys::Handle handle = 0;
    if (const int64_t error = check_descriptor(args[0], handle); error != 0) {
        return error;
    }
    const mm::VirtAddr buffer{static_cast<uintptr_t>(args[1])};
    const size_t length =
        static_cast<size_t>(args[2] < kMaxWriteLength ? args[2] : kMaxWriteLength);
    if (sys::is_pipe(handle)) {
        return write_chunks(buffer, length, [handle](lib::StringView data, size_t& count) {
            return sys::write(handle, data, count);
        });
    }
    const fs::VfsGuard guard;
    if (vmm::copy_from_user(proc::current_address_space(), buffer,
                            lib::Span<uint8_t>{transfer, length}) != vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    size_t count = 0;
    const sys::Status status = sys::write(
        handle, lib::StringView{reinterpret_cast<const char*>(transfer), length}, count);
    if (status != sys::Status::kOk && count == 0) {
        return error_of(status);
    }
    return static_cast<int64_t>(count);
}

int64_t write_stream(const Arguments& args) {
    const mm::VirtAddr buffer{static_cast<uintptr_t>(args[1])};
    const size_t length =
        static_cast<size_t>(args[2] < kMaxWriteLength ? args[2] : kMaxWriteLength);
    const int64_t result =
        write_chunks(buffer, length, [](lib::StringView data, size_t& count) {
            return sys::write_output(data, count);
        });
    if (result == kErrorBrokenPipe) {
        // Nobody reads the program's output any more: it ends, as a Unix program
        // does on SIGPIPE, rather than run on with nowhere to write.
        proc::exit(kExitBrokenPipe);
    }
    return result;
}

int64_t read_stream(const Arguments& args) {
    const mm::VirtAddr buffer{static_cast<uintptr_t>(args[1])};
    const size_t length = static_cast<size_t>(args[2] < kMaxReadLength ? args[2] : kMaxReadLength);
    const vmm::AddressSpace& space = proc::current_address_space();
    if (vmm::check_user_range(space, buffer, length, vmm::kUserAccessWrite) != vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    char line[kStreamChunk];
    size_t count = 0;
    const size_t wanted = length < sizeof(line) ? length : sizeof(line);
    if (const sys::Status status = sys::read_input(lib::Span<char>{line, wanted}, count);
        status != sys::Status::kOk && count == 0) {
        return error_of(status);
    }
    if (vmm::copy_to_user(space, buffer, {reinterpret_cast<const uint8_t*>(line), count}) !=
        vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    return static_cast<int64_t>(count);
}

int64_t close(const Arguments& args) {
    sys::Handle handle = 0;
    if (const int64_t error = check_descriptor(args[0], handle); error != 0) {
        return error;
    }
    const sys::Status status = sys::close(handle);
    return status == sys::Status::kOk ? 0 : error_of(status);
}

int64_t stat(const Arguments& args) {
    if (args[2] < sizeof(FileRecord)) {
        return kErrorInvalidArgument;
    }
    sys::FileStat info;
    {
        const fs::VfsGuard guard;
        lib::StringView path;
        if (const int64_t error = take_path(args[0], path); error != 0) {
            return error;
        }
        if (const sys::Status status = sys::stat(path, info); status != sys::Status::kOk) {
            return error_of(status);
        }
    }
    FileRecord record{};
    record.m_size = info.m_size;
    record.m_id = info.m_id;
    record.m_type = static_cast<uint8_t>(
        info.m_type == sys::FileType::kDirectory ? FileType::kDirectory : FileType::kFile);
    record.m_read_only = info.m_read_only ? 1 : 0;
    record.m_attributes = info.m_attributes;
    record.m_created = to_record(info.m_created);
    record.m_modified = to_record(info.m_modified);
    record.m_accessed = to_record(info.m_accessed);
    sys::copy_string(lib::StringView{info.m_fs_type}, record.m_file_system);
    const mm::VirtAddr buffer{static_cast<uintptr_t>(args[1])};
    const lib::Span<const uint8_t> bytes{reinterpret_cast<const uint8_t*>(&record),
                                         sizeof(record)};
    if (vmm::copy_to_user(proc::current_address_space(), buffer, bytes) != vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    return static_cast<int64_t>(sizeof(record));
}

}  // namespace valk::syscall::calls
