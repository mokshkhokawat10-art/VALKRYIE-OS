#include "fs/initrd.hpp"

#include <stddef.h>
#include <stdint.h>

#include "fs/path.hpp"
#include "fs/vfs.hpp"

namespace valk::fs::initrd {

namespace {

// Each entry's path, made absolute and normalized ("./etc/motd" → "/etc/motd").
// Archive paths are relative to the archive's root, so they resolve from "/".
constinit char normalized[kMaxPath + 1] = {};

void record_failure(Result& result, lib::StringView path) {
    const size_t count = path.size() < ustar::kMaxPathLength ? path.size() : ustar::kMaxPathLength;
    for (size_t i = 0; i < count; ++i) {
        result.m_failed_path[i] = path[i];
    }
    result.m_failed_path[count] = '\0';
}

[[nodiscard]] Status to_fs_status(PathStatus status) {
    switch (status) {
    case PathStatus::kOk:
        return Status::kOk;
    case PathStatus::kNameTooLong:
        return Status::kNameTooLong;
    case PathStatus::kEmpty:
    case PathStatus::kTooLong:
        break;
    }
    return Status::kPathTooLong;
}

// Writes a file's data, replacing what an earlier entry of the same name left.
[[nodiscard]] Status store_file(lib::StringView path, lib::Span<const char> data) {
    lib::StringView parent_path;
    lib::StringView name;
    if (!split_parent(path, parent_path, name)) {
        return Status::kIsDirectory;  // the root
    }
    Node* parent = nullptr;
    if (const Status status = make_directories(parent_path, parent); status != Status::kOk) {
        return status;
    }
    Node* file = nullptr;
    Status status = parent->create(name, NodeType::kFile, file);
    if (status == Status::kExists) {
        status = parent->lookup(name, file);
        if (status == Status::kOk) {
            status = file->truncate(0);
        }
    }
    if (status != Status::kOk) {
        return status;
    }
    size_t written = 0;
    status = file->write(0, lib::StringView{data.data(), data.size()}, written);
    return status;
}

}  // namespace

bool unpack(lib::Span<const char> archive, Result& result) {
    result = Result{};
    ustar::Reader reader{archive};
    ustar::Entry entry;
    for (;;) {
        const ustar::Status status = reader.next(entry);
        if (status != ustar::Status::kOk) {
            result.m_archive_status = status;
            if (status != ustar::Status::kEnd) {
                record_failure(result, entry.path());
            }
            return status == ustar::Status::kEnd;
        }
        if (entry.m_type == ustar::EntryType::kOther) {
            ++result.m_skipped;
            continue;
        }
        size_t length = 0;
        const PathStatus path_status = normalize("/", entry.path(), normalized, length);
        if (path_status == PathStatus::kEmpty) {
            continue;  // no name at all
        }
        Status fs_status = to_fs_status(path_status);
        const lib::StringView path{normalized, length};
        if (fs_status == Status::kOk && path == "/") {
            continue;  // "./", the archive's root
        }
        if (fs_status == Status::kOk) {
            if (entry.m_type == ustar::EntryType::kDirectory) {
                Node* directory = nullptr;
                fs_status = make_directories(path, directory);
                if (fs_status == Status::kOk) {
                    ++result.m_directories;
                }
            } else {
                fs_status = store_file(path, entry.m_data);
                if (fs_status == Status::kOk) {
                    ++result.m_files;
                    result.m_bytes += entry.m_data.size();
                }
            }
        }
        if (fs_status != Status::kOk) {
            result.m_fs_status = fs_status;
            record_failure(result, entry.path());
            return false;
        }
    }
}

}  // namespace valk::fs::initrd
