// The file services of include/sys/fs.hpp (ROADMAP 5.1, 5.5, 9.4-9.6, 9.8):
// handles, pipes, standard streams, the current directory of each process,
// mounts, metadata, rename and sync over the
// VFS. Writes are checked against the VFS's access rules (fs/access.hpp) when
// a handle is opened for writing, so a read-only mount or file refuses the
// open itself. A handle belongs to the process whose thread opened it
// (open_files.hpp, ROADMAP 9.6); the system calls of ring-3 programs come
// through here too (kernel/syscall/file_calls.cpp).
//
// Every call holds the VFS lock (fs::VfsGuard): the VFS and its file systems
// are not synchronized otherwise. Before ROADMAP 9.4 the calls ran with
// interrupts off instead; a disk file system waits for its device, so the
// lock is a sleeping one and interrupts stay on. Reads and writes go in the
// caller's chunks, so no call holds the lock for long.

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "directories.hpp"
#include "drivers/rtc.hpp"
#include "fs/access.hpp"
#include "fs/filesystem.hpp"
#include "fs/mounts.hpp"
#include "fs/node.hpp"
#include "fs/path.hpp"
#include "fs/ramfs.hpp"
#include "fs/vfs.hpp"
#include "fs_status.hpp"
#include "open_files.hpp"
#include "pipes.hpp"
#include "sys/console.hpp"
#include "sys/fs.hpp"

namespace valk::sys {

namespace open_files = services::open_files;
namespace directories = services::directories;
namespace pipes = services::pipes;
using open_files::OpenFile;

namespace {

static_assert(fs::kMaxName == kMaxName && fs::kMaxPath == kMaxPath,
              "the service API's limits are the VFS's");
static_assert(kAttrReadOnly == fs::kAttributeReadOnly && kAttrHidden == fs::kAttributeHidden &&
                  kAttrSystem == fs::kAttributeSystem && kAttrArchive == fs::kAttributeArchive,
              "the service API's attribute bits are the VFS's");

constexpr uint32_t kKnownFlags = kOpenRead | kOpenWrite | kOpenCreate | kOpenTruncate | kOpenAppend;

// The last path resolved, normalized; the second one of a two-path call.
// Used under the VFS lock only.
constinit char resolved[kMaxPath + 1] = {};
constinit char resolved_target[kMaxPath + 1] = {};
// holds_current(): the directory of one process at a time.
constinit char somewhere[kMaxPath + 1] = {};

[[nodiscard]] Status from_fs(fs::Status status) {
    switch (status) {
    case fs::Status::kOk:
        return Status::kOk;
    case fs::Status::kNotFound:
        return Status::kNotFound;
    case fs::Status::kNotDirectory:
        return Status::kNotDirectory;
    case fs::Status::kIsDirectory:
        return Status::kIsDirectory;
    case fs::Status::kExists:
        return Status::kExists;
    case fs::Status::kNameTooLong:
    case fs::Status::kPathTooLong:
        return Status::kNameTooLong;
    case fs::Status::kNoMemory:
        return Status::kNoMemory;
    case fs::Status::kNotMounted:
        return Status::kNotReady;
    case fs::Status::kIoError:
        return Status::kIoError;
    case fs::Status::kNoSpace:
        return Status::kNoSpace;
    case fs::Status::kNotEmpty:
        return Status::kNotEmpty;
    case fs::Status::kReadOnly:
        return Status::kReadOnly;
    case fs::Status::kBusy:
        return Status::kBusy;
    case fs::Status::kCorrupt:
        return Status::kCorrupt;
    case fs::Status::kNotSupported:
        return Status::kUnsupported;
    case fs::Status::kFileTooLarge:
        return Status::kTooLarge;
    case fs::Status::kCrossDevice:
        return Status::kCrossDevice;
    case fs::Status::kPermissionDenied:
        return Status::kPermissionDenied;
    case fs::Status::kInvalidMove:
    case fs::Status::kInvalidName:
    case fs::Status::kInvalidPath:
    case fs::Status::kInvalidOffset:
        break;
    }
    return Status::kInvalidArgument;
}

// `path` against the current directory, normalized into `buffer`.
[[nodiscard]] Status resolve_into(lib::StringView path, char (&buffer)[kMaxPath + 1],
                                  lib::StringView& out) {
    size_t length = 0;
    switch (fs::normalize(directories::current(), path, buffer, length)) {
    case fs::PathStatus::kOk:
        out = lib::StringView{buffer, length};
        return Status::kOk;
    case fs::PathStatus::kEmpty:
        return Status::kInvalidArgument;
    case fs::PathStatus::kNameTooLong:
    case fs::PathStatus::kTooLong:
        break;
    }
    return Status::kNameTooLong;
}

// `path` against the current directory, normalized into `resolved`.
[[nodiscard]] Status resolve(lib::StringView path, lib::StringView& out) {
    return resolve_into(path, resolved, out);
}

// The path lookup_path() resolved last.
[[nodiscard]] lib::StringView last_resolved() {
    size_t length = 0;
    while (length < kMaxPath && resolved[length] != '\0') {
        ++length;
    }
    return lib::StringView{resolved, length};
}

// fs::DateTime (the clock's) as the service API's.
[[nodiscard]] DateTime to_sys(const fs::DateTime& time) {
    DateTime out;
    out.m_year = time.m_year;
    out.m_month = time.m_month;
    out.m_day = time.m_day;
    out.m_hour = time.m_hour;
    out.m_minute = time.m_minute;
    out.m_second = time.m_second;
    if (time.m_year != 0 && drivers::rtc::is_valid(time)) {
        out.m_weekday = drivers::rtc::weekday(time.m_year, time.m_month, time.m_day);
    }
    return out;
}

[[nodiscard]] Status lookup_path(lib::StringView path, fs::Node*& node) {
    if (!fs::mounted()) {
        return Status::kNotReady;
    }
    lib::StringView absolute;
    if (const Status status = resolve(path, absolute); status != Status::kOk) {
        return status;
    }
    return from_fs(fs::lookup(absolute, node));
}

[[nodiscard]] Status create_at(lib::StringView path, fs::NodeType type, fs::Node*& node) {
    if (!fs::mounted()) {
        return Status::kNotReady;
    }
    lib::StringView absolute;
    if (const Status status = resolve(path, absolute); status != Status::kOk) {
        return status;
    }
    return from_fs(fs::create(absolute, type, node));
}

[[nodiscard]] FileType to_sys(fs::NodeType type) {
    return type == fs::NodeType::kDirectory ? FileType::kDirectory : FileType::kFile;
}

// Whether the normalized `path` is the directory `here` or above it: as text,
// then as nodes, because FAT32 names ignore case and have short aliases, so a
// path spelled otherwise can name the same directory.
[[nodiscard]] bool is_at_or_above(lib::StringView path, lib::StringView here) {
    if (here.size() >= path.size() && here.substr(0, path.size()) == path &&
        (here.size() == path.size() || here[path.size()] == '/')) {
        return true;
    }
    fs::Node* node = nullptr;
    if (fs::lookup(path, node) != fs::Status::kOk || node->type() != fs::NodeType::kDirectory) {
        return false;
    }
    for (size_t end = 1; end <= here.size(); ++end) {
        if (end != here.size() && here[end] != '/') {
            continue;
        }
        fs::Node* above = nullptr;
        if (fs::lookup(here.substr(0, end), above) != fs::Status::kOk) {
            return false;
        }
        if (above == node) {
            return true;
        }
    }
    return false;
}

// Whether `path` is the root, or the current directory of a process or above it.
[[nodiscard]] bool holds_current(lib::StringView path) {
    if (path.size() == 1) {
        return true;
    }
    for (size_t i = 0; i < directories::kMaxEntries; ++i) {
        const size_t length = directories::copy_entry(i, somewhere);
        if (length > 1 && is_at_or_above(path, lib::StringView{somewhere, length})) {
            return true;
        }
    }
    return false;
}

}  // namespace

Status detail::status_of(fs::Status status) {
    return from_fs(status);
}

Status open(lib::StringView path, uint32_t flags, Handle& out) {
    if ((flags & ~kKnownFlags) != 0 || (flags & (kOpenRead | kOpenWrite)) == 0) {
        return Status::kInvalidArgument;
    }
    const fs::VfsGuard guard;
    // The slot first: without one, nothing is created or emptied.
    Handle handle = 0;
    OpenFile* const file = open_files::free_slot(handle);
    if (file == nullptr) {
        return Status::kTooManyHandles;
    }
    fs::Node* node = nullptr;
    Status status = lookup_path(path, node);
    if (status == Status::kNotFound && (flags & kOpenCreate) != 0 && (flags & kOpenWrite) != 0) {
        status = create_at(path, fs::NodeType::kFile, node);
    }
    if (status != Status::kOk) {
        return status;
    }
    const bool directory = node->type() == fs::NodeType::kDirectory;
    if (directory && (flags & (kOpenWrite | kOpenTruncate | kOpenAppend)) != 0) {
        return Status::kIsDirectory;
    }
    if ((flags & (kOpenWrite | kOpenTruncate | kOpenAppend)) != 0) {
        if (const fs::Status allowed = fs::access(last_resolved(), *node, fs::Access::kWrite);
            allowed != fs::Status::kOk) {
            return from_fs(allowed);
        }
    }
    if ((flags & kOpenTruncate) != 0 && (flags & kOpenWrite) != 0) {
        if (const fs::Status truncated = node->truncate(0); truncated != fs::Status::kOk) {
            return from_fs(truncated);
        }
    }
    *file = OpenFile{node, 0, flags, pipes::kNoPipe};
    out = handle;
    return Status::kOk;
}

Status close(Handle handle) {
    const fs::VfsGuard guard;
    OpenFile* const file = open_files::find(handle);
    if (file == nullptr) {
        return Status::kBadHandle;
    }
    open_files::clear(*file);
    return Status::kOk;
}

Status read(Handle handle, lib::Span<char> buffer, size_t& count) {
    count = 0;
    // A pipe end first, without the VFS lock: read() may wait for the writer, who
    // may need the lock meanwhile (ROADMAP 9.8).
    pipes::PipeId pipe = pipes::kNoPipe;
    switch (open_files::take_pipe(handle, kOpenRead, pipe)) {
    case open_files::PipeLookup::kBadHandle:
        return Status::kBadHandle;
    case open_files::PipeLookup::kPipe: {
        const Status status = pipes::read(pipe, buffer, count, false);
        pipes::release(pipe, pipes::End::kRead);
        return status;
    }
    case open_files::PipeLookup::kNotPipe:
        break;
    }
    const fs::VfsGuard guard;
    OpenFile* const file = open_files::find(handle);
    if (file == nullptr || (file->m_flags & kOpenRead) == 0) {
        return Status::kBadHandle;
    }
    const fs::Status status = file->m_node->read(file->m_offset, buffer, count);
    file->m_offset += count;
    return from_fs(status);
}

Status write(Handle handle, lib::StringView data, size_t& count) {
    count = 0;
    pipes::PipeId pipe = pipes::kNoPipe;
    switch (open_files::take_pipe(handle, kOpenWrite, pipe)) {
    case open_files::PipeLookup::kBadHandle:
        return Status::kBadHandle;
    case open_files::PipeLookup::kPipe: {
        const Status status = pipes::write(pipe, data, count);
        pipes::release(pipe, pipes::End::kWrite);
        return status;
    }
    case open_files::PipeLookup::kNotPipe:
        break;
    }
    const fs::VfsGuard guard;
    OpenFile* const file = open_files::find(handle);
    if (file == nullptr || (file->m_flags & kOpenWrite) == 0) {
        return Status::kBadHandle;
    }
    if ((file->m_flags & kOpenAppend) != 0) {
        file->m_offset = file->m_node->size();
    }
    const fs::Status status = file->m_node->write(file->m_offset, data, count);
    file->m_offset += count;
    return from_fs(status);
}

Status read_dir(Handle handle, size_t index, DirEntry& out) {
    const fs::VfsGuard guard;
    OpenFile* const file = open_files::find(handle);
    if (file == nullptr) {
        return Status::kBadHandle;
    }
    if (file->is_pipe()) {
        return Status::kNotDirectory;
    }
    fs::Node* child = nullptr;
    if (const fs::Status status = file->m_node->child_at(index, child); status != fs::Status::kOk) {
        return from_fs(status);
    }
    copy_string(child->name(), out.m_name);
    out.m_type = to_sys(child->type());
    out.m_size = child->size();
    return Status::kOk;
}

Status stat(lib::StringView path, FileStat& out) {
    const fs::VfsGuard guard;
    fs::Node* node = nullptr;
    if (const Status status = lookup_path(path, node); status != Status::kOk) {
        return status;
    }
    const lib::StringView absolute = last_resolved();
    fs::Metadata metadata;
    if (const fs::Status status = node->metadata(metadata); status != fs::Status::kOk) {
        return from_fs(status);
    }
    out = FileStat{};
    out.m_type = to_sys(metadata.m_type);
    out.m_size = metadata.m_size;
    out.m_id = metadata.m_id;
    out.m_attributes = metadata.m_attributes;  // the same bits (sys/fs.hpp, fs/node.hpp)
    out.m_has_times = metadata.m_modified.m_year != 0 || metadata.m_created.m_year != 0;
    out.m_created = to_sys(metadata.m_created);
    out.m_modified = to_sys(metadata.m_modified);
    out.m_accessed = to_sys(metadata.m_accessed);
    const fs::FileSystem* const holder = fs::file_system_of(absolute);
    out.m_read_only =
        fs::policy_of(absolute).m_read_only || (holder != nullptr && holder->read_only());
    copy_string(holder != nullptr ? holder->type_name() : lib::StringView{"ramfs"}, out.m_fs_type);
    out.m_holds_mount = fs::holds_mount(absolute);
    return Status::kOk;
}

Status make_directory(lib::StringView path) {
    const fs::VfsGuard guard;
    fs::Node* node = nullptr;
    return create_at(path, fs::NodeType::kDirectory, node);
}

Status create_file(lib::StringView path) {
    const fs::VfsGuard guard;
    fs::Node* node = nullptr;
    return create_at(path, fs::NodeType::kFile, node);
}

Status change_directory(lib::StringView path) {
    const fs::VfsGuard guard;
    fs::Node* node = nullptr;
    if (const Status status = lookup_path(path, node); status != Status::kOk) {
        return status;
    }
    if (node->type() != fs::NodeType::kDirectory) {
        return Status::kNotDirectory;
    }
    directories::set_current(last_resolved());
    return Status::kOk;
}

Status current_directory(lib::Span<char> buffer, size_t& length) {
    const fs::VfsGuard guard;
    const lib::StringView here = directories::current();
    if (buffer.size() < here.size()) {
        return Status::kNameTooLong;
    }
    for (size_t i = 0; i < here.size(); ++i) {
        buffer[i] = here[i];
    }
    length = here.size();
    return Status::kOk;
}

// ---- ROADMAP 9.8: standard streams and pipes ------------------------------------------------

Status make_pipe(Handle& read_end, Handle& write_end) {
    const fs::VfsGuard guard;  // the table's entries change under the VFS lock
    Handle reader = 0;
    OpenFile* const read_file = open_files::free_slot(reader);
    if (read_file == nullptr) {
        return Status::kTooManyHandles;
    }
    const pipes::PipeId pipe = pipes::create();
    if (pipe == pipes::kNoPipe) {
        return Status::kTooManyHandles;
    }
    *read_file = OpenFile{nullptr, 0, kOpenRead, pipe};
    Handle writer = 0;
    OpenFile* const write_file = open_files::free_slot(writer);
    if (write_file == nullptr) {
        open_files::clear(*read_file);
        pipes::release(pipe, pipes::End::kWrite);  // the pipe is free again
        return Status::kTooManyHandles;
    }
    *write_file = OpenFile{nullptr, 0, kOpenWrite, pipe};
    read_end = reader;
    write_end = writer;
    return Status::kOk;
}

bool is_pipe(Handle handle) {
    const arch::InterruptGuard guard;
    const OpenFile* const file = open_files::find(handle);
    return file != nullptr && file->is_pipe();
}

Status redirect(Stream stream, Handle handle) {
    const fs::VfsGuard guard;
    OpenFile target;
    if (handle != kConsole) {
        const OpenFile* const file = open_files::find(handle);
        const uint32_t needed = stream == Stream::kOutput ? kOpenWrite : kOpenRead;
        if (file == nullptr || (file->m_flags & needed) == 0) {
            return Status::kBadHandle;
        }
        if (!file->is_pipe() && file->m_node->type() == fs::NodeType::kDirectory) {
            return Status::kIsDirectory;
        }
        target = *file;
        if (stream == Stream::kOutput && !file->is_pipe()) {
            // Each process that inherits it has a position of its own: at the end, so
            // that none overwrites what another wrote.
            target.m_flags |= kOpenAppend;
        }
    }
    open_files::set_stream(stream == Stream::kOutput ? open_files::Stream::kOutput
                                                     : open_files::Stream::kInput,
                           target);
    return Status::kOk;
}

bool is_redirected(Stream stream) {
    return open_files::stream(stream == Stream::kOutput ? open_files::Stream::kOutput
                                                        : open_files::Stream::kInput) != nullptr;
}

Status write_output(lib::StringView data, size_t& count) {
    count = 0;
    pipes::PipeId pipe = pipes::kNoPipe;
    if (open_files::stream_pipe(open_files::Stream::kOutput, pipe)) {
        const Status status = pipes::write(pipe, data, count);
        pipes::release(pipe, pipes::End::kWrite);
        return status;
    }
    {
        const fs::VfsGuard guard;
        OpenFile* const file = open_files::stream(open_files::Stream::kOutput);
        if (file != nullptr) {
            const fs::Status status = file->m_node->write(file->m_node->size(), data, count);
            return from_fs(status);
        }
    }
    write_console(data);
    count = data.size();
    return Status::kOk;
}

Status read_input(lib::Span<char> buffer, size_t& count) {
    count = 0;
    pipes::PipeId pipe = pipes::kNoPipe;
    if (open_files::stream_pipe(open_files::Stream::kInput, pipe)) {
        const Status status = pipes::read(pipe, buffer, count, true);
        pipes::release(pipe, pipes::End::kRead);
        return status;
    }
    const fs::VfsGuard guard;
    OpenFile* const file = open_files::stream(open_files::Stream::kInput);
    if (file == nullptr) {
        return Status::kBadHandle;
    }
    const fs::Status status = file->m_node->read(file->m_offset, buffer, count);
    // One line at a time, as from the keyboard: the rest is the next read's.
    for (size_t i = 0; i < count; ++i) {
        if (buffer[i] == '\n') {
            count = i + 1;
            break;
        }
    }
    file->m_offset += count;
    return from_fs(status);
}

// ---- ROADMAP 9.4 --------------------------------------------------------------------------

Status remove(lib::StringView path) {
    const fs::VfsGuard guard;
    if (!fs::mounted()) {
        return Status::kNotReady;
    }
    lib::StringView absolute;
    if (const Status status = resolve(path, absolute); status != Status::kOk) {
        return status;
    }
    fs::Node* node = nullptr;
    if (const fs::Status status = fs::lookup(absolute, node); status != fs::Status::kOk) {
        return from_fs(status);
    }
    if (open_files::is_open(*node) || holds_current(absolute)) {
        return Status::kBusy;
    }
    return from_fs(fs::remove(absolute));
}

Status truncate(lib::StringView path, uint64_t length) {
    const fs::VfsGuard guard;
    fs::Node* node = nullptr;
    if (const Status status = lookup_path(path, node); status != Status::kOk) {
        return status;
    }
    if (node->type() == fs::NodeType::kDirectory) {
        return Status::kIsDirectory;
    }
    if (const fs::Status allowed = fs::access(last_resolved(), *node, fs::Access::kWrite);
        allowed != fs::Status::kOk) {
        return from_fs(allowed);
    }
    return from_fs(node->truncate(length));
}

Status mount(lib::StringView device, lib::StringView path, uint32_t flags) {
    if ((flags & ~kMountReadOnly) != 0) {
        return Status::kInvalidArgument;
    }
    const fs::VfsGuard guard;
    lib::StringView absolute;
    if (const Status status = resolve(path, absolute); status != Status::kOk) {
        return status;
    }
    uint32_t mount_flags = fs::kMountCreatePath;
    if ((flags & kMountReadOnly) != 0) {
        mount_flags |= fs::kMountReadOnly;
    }
    return from_fs(fs::mount_device(device, absolute, mount_flags));
}

Status unmount(lib::StringView path) {
    const fs::VfsGuard guard;
    lib::StringView absolute;
    if (const Status status = resolve(path, absolute); status != Status::kOk) {
        return status;
    }
    fs::FileSystem* const mounted = fs::mounted_at(absolute);
    if (mounted == nullptr) {
        return Status::kNotFound;
    }
    if (open_files::is_in_use(*mounted) || holds_current(absolute)) {
        return Status::kBusy;
    }
    return from_fs(fs::unmount_path(absolute));
}

Status mount_info(size_t index, MountInfo& out) {
    const fs::VfsGuard guard;
    out = MountInfo{};
    if (index == 0) {
        copy_string("/", out.m_path);
        copy_string("ramfs", out.m_type);
        out.m_used_bytes = fs::ramfs::stats().m_bytes;
        return fs::mounted() ? Status::kOk : Status::kNotReady;
    }
    fs::MountPoint point;
    if (!fs::mount_at(index - 1, point)) {
        return Status::kNotFound;
    }
    fs::FileSystem& mounted = *point.m_fs;
    copy_string(point.path(), out.m_path);
    copy_string(mounted.type_name(), out.m_type);
    copy_string(mounted.source(), out.m_device);
    copy_string(mounted.label(), out.m_label);
    out.m_read_only = mounted.read_only();
    fs::Usage usage;
    if (mounted.usage(usage) == fs::Status::kOk) {
        out.m_has_capacity = true;
        out.m_block_size = usage.m_block_size;
        out.m_total_bytes = usage.m_total_bytes;
        out.m_free_bytes = usage.m_free_bytes;
        out.m_used_bytes = usage.m_total_bytes - usage.m_free_bytes;
    }
    return Status::kOk;
}

// ---- ROADMAP 9.5 --------------------------------------------------------------------------

Status rename(lib::StringView from, lib::StringView to) {
    const fs::VfsGuard guard;
    if (!fs::mounted()) {
        return Status::kNotReady;
    }
    lib::StringView source;
    lib::StringView target;
    if (const Status status = resolve(from, source); status != Status::kOk) {
        return status;
    }
    if (const Status status = resolve_into(to, resolved_target, target); status != Status::kOk) {
        return status;
    }
    // The current directory is a path: moving it, or a directory above it,
    // would leave it naming nothing.
    if (holds_current(source)) {
        return Status::kBusy;
    }
    return from_fs(fs::rename(source, target));
}

Status set_attributes(lib::StringView path, uint32_t attributes) {
    const fs::VfsGuard guard;
    if (!fs::mounted()) {
        return Status::kNotReady;
    }
    if ((attributes & ~(kAttrReadOnly | kAttrHidden | kAttrSystem | kAttrArchive)) != 0) {
        return Status::kInvalidArgument;
    }
    lib::StringView absolute;
    if (const Status status = resolve(path, absolute); status != Status::kOk) {
        return status;
    }
    return from_fs(fs::set_attributes(absolute, attributes));
}

Status sync(uint32_t flags) {
    if ((flags & ~kSyncInvalidate) != 0) {
        return Status::kInvalidArgument;
    }
    return from_fs(fs::sync_all((flags & kSyncInvalidate) != 0));
}

}  // namespace valk::sys
