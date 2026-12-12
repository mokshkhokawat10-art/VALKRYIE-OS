// The file services of include/sys/fs.hpp (ROADMAP 5.1, 5.5): handles and
// the current directory over the VFS.
//
// Every call runs with interrupts off: the VFS is not synchronized, and on one
// CPU that keeps other threads out until it is done. Reads and writes go in
// the caller's chunks, so the time with interrupts off stays short.

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "fs/node.hpp"
#include "fs/path.hpp"
#include "fs/vfs.hpp"
#include "sys/fs.hpp"

namespace valk::sys {

namespace {

static_assert(fs::kMaxName == kMaxName && fs::kMaxPath == kMaxPath,
              "the service API's limits are the VFS's");

// Handles 0-2 stay free for standard input, output and error (P2).
constexpr Handle kFirstHandle = 3;
constexpr size_t kMaxHandles = 16;
constexpr uint32_t kKnownFlags = kOpenRead | kOpenWrite | kOpenCreate | kOpenTruncate | kOpenAppend;

struct OpenFile {
    fs::Node* m_node = nullptr;  // nullptr: the slot is free
    uint64_t m_offset = 0;
    uint32_t m_flags = 0;
};

constinit OpenFile open_files[kMaxHandles] = {};

// The current directory: always normalized.
constinit char current[kMaxPath + 1] = "/";
constinit size_t current_length = 1;

// The last path resolved, normalized. Used under the interrupt guard only.
constinit char resolved[kMaxPath + 1] = {};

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
    case fs::Status::kInvalidName:
    case fs::Status::kInvalidPath:
    case fs::Status::kInvalidOffset:
        break;
    }
    return Status::kInvalidArgument;
}

// `path` against the current directory, normalized into `resolved`.
[[nodiscard]] Status resolve(lib::StringView path, lib::StringView& out) {
    size_t length = 0;
    switch (fs::normalize(lib::StringView{current, current_length}, path, resolved, length)) {
    case fs::PathStatus::kOk:
        out = lib::StringView{resolved, length};
        return Status::kOk;
    case fs::PathStatus::kEmpty:
        return Status::kInvalidArgument;
    case fs::PathStatus::kNameTooLong:
    case fs::PathStatus::kTooLong:
        break;
    }
    return Status::kNameTooLong;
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

[[nodiscard]] OpenFile* slot(Handle handle) {
    if (handle < kFirstHandle || handle >= kFirstHandle + static_cast<Handle>(kMaxHandles)) {
        return nullptr;
    }
    OpenFile& file = open_files[handle - kFirstHandle];
    return file.m_node != nullptr ? &file : nullptr;
}

[[nodiscard]] FileType to_sys(fs::NodeType type) {
    return type == fs::NodeType::kDirectory ? FileType::kDirectory : FileType::kFile;
}

}  // namespace

Status open(lib::StringView path, uint32_t flags, Handle& out) {
    if ((flags & ~kKnownFlags) != 0 || (flags & (kOpenRead | kOpenWrite)) == 0) {
        return Status::kInvalidArgument;
    }
    const arch::InterruptGuard guard;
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
    for (size_t i = 0; i < kMaxHandles; ++i) {
        if (open_files[i].m_node != nullptr) {
            continue;
        }
        if ((flags & kOpenTruncate) != 0 && (flags & kOpenWrite) != 0) {
            if (const fs::Status truncated = node->truncate(); truncated != fs::Status::kOk) {
                return from_fs(truncated);
            }
        }
        open_files[i] = OpenFile{node, 0, flags};
        out = kFirstHandle + static_cast<Handle>(i);
        return Status::kOk;
    }
    return Status::kTooManyHandles;
}

Status close(Handle handle) {
    const arch::InterruptGuard guard;
    OpenFile* const file = slot(handle);
    if (file == nullptr) {
        return Status::kBadHandle;
    }
    *file = OpenFile{};
    return Status::kOk;
}

Status read(Handle handle, lib::Span<char> buffer, size_t& count) {
    count = 0;
    const arch::InterruptGuard guard;
    OpenFile* const file = slot(handle);
    if (file == nullptr || (file->m_flags & kOpenRead) == 0) {
        return Status::kBadHandle;
    }
    const fs::Status status = file->m_node->read(file->m_offset, buffer, count);
    file->m_offset += count;
    return from_fs(status);
}

Status write(Handle handle, lib::StringView data, size_t& count) {
    count = 0;
    const arch::InterruptGuard guard;
    OpenFile* const file = slot(handle);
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
    const arch::InterruptGuard guard;
    OpenFile* const file = slot(handle);
    if (file == nullptr) {
        return Status::kBadHandle;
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
    const arch::InterruptGuard guard;
    fs::Node* node = nullptr;
    if (const Status status = lookup_path(path, node); status != Status::kOk) {
        return status;
    }
    out.m_type = to_sys(node->type());
    out.m_size = node->size();
    out.m_id = node->id();
    return Status::kOk;
}

Status make_directory(lib::StringView path) {
    const arch::InterruptGuard guard;
    fs::Node* node = nullptr;
    return create_at(path, fs::NodeType::kDirectory, node);
}

Status create_file(lib::StringView path) {
    const arch::InterruptGuard guard;
    fs::Node* node = nullptr;
    return create_at(path, fs::NodeType::kFile, node);
}

Status change_directory(lib::StringView path) {
    const arch::InterruptGuard guard;
    fs::Node* node = nullptr;
    if (const Status status = lookup_path(path, node); status != Status::kOk) {
        return status;
    }
    if (node->type() != fs::NodeType::kDirectory) {
        return Status::kNotDirectory;
    }
    // lookup_path() left the normalized path in `resolved`.
    size_t length = 0;
    while (length < kMaxPath && resolved[length] != '\0') {
        current[length] = resolved[length];
        ++length;
    }
    current[length] = '\0';
    current_length = length;
    return Status::kOk;
}

Status current_directory(lib::Span<char> buffer, size_t& length) {
    const arch::InterruptGuard guard;
    if (buffer.size() < current_length) {
        return Status::kNameTooLong;
    }
    for (size_t i = 0; i < current_length; ++i) {
        buffer[i] = current[i];
    }
    length = current_length;
    return Status::kOk;
}

}  // namespace valk::sys
