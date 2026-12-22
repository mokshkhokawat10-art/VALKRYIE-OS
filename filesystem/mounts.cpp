// Mounting block devices (ROADMAP 9.4, fs/mounts.hpp).

#include "fs/mounts.hpp"

#include <stddef.h>
#include <stdint.h>

#include "core/log.hpp"
#include "fs/fat32.hpp"
#include "fs/filesystem.hpp"
#include "fs/path.hpp"
#include "fs/vfs.hpp"
#include "lib/fixed_string.hpp"
#include "lib/string_view.hpp"
#include "storage/io.hpp"
#include "storage/registry.hpp"

namespace valk::fs {

namespace io = storage::io;

namespace {

constexpr lib::StringView kMountRoot = "/mnt";

void log_mounted(FileSystem& fs, lib::StringView path) {
    Usage usage;
    static_cast<void>(fs.usage(usage));
    log::info("fs: %s: %s volume \"%s\" mounted on %s (%s), %u MiB, %u MiB free, "
              "%u-byte clusters",
              fs.source(), fs.type_name(), fs.label(), path,
              fs.read_only() ? "read-only" : "read-write", usage.m_total_bytes >> 20,
              usage.m_free_bytes >> 20, usage.m_block_size);
}

}  // namespace

Status detect(storage::DeviceId id, Detection& out) {
    out = Detection{};
    const Status status = fat32::probe(id, out.m_fat32);
    switch (status) {
    case Status::kOk:
        out.m_kind = FsKind::kFat32;
        return Status::kOk;
    case Status::kNotSupported:
        return Status::kOk;  // readable, but not FAT32
    default:
        return status;
    }
}

bool device_mount_point(lib::StringView device, char (&path)[kMaxPath + 1], size_t& length) {
    const VfsGuard guard;
    MountPoint point;
    for (size_t i = 0; mount_at(i, point); ++i) {
        if (point.m_fs->source() == device) {
            for (size_t c = 0; c <= point.m_path_length; ++c) {
                path[c] = point.m_path[c];
            }
            length = point.m_path_length;
            return true;
        }
    }
    return false;
}

Status mount_device(lib::StringView device, lib::StringView path, uint32_t flags) {
    const VfsGuard guard;
    storage::DeviceId id = storage::kNoDevice;
    if (io::find(device, id) != io::Status::kOk) {
        return Status::kNotFound;
    }
    char existing[kMaxPath + 1] = {};
    size_t existing_length = 0;
    if (device_mount_point(device, existing, existing_length)) {
        return Status::kBusy;
    }
    if (mounted_at(path) != nullptr) {
        return Status::kBusy;
    }
    // The file system first: a refused mount creates no directory.
    Detection found;
    Status status = detect(id, found);
    if (status != Status::kOk) {
        return status;
    }
    if (found.m_kind != FsKind::kFat32) {
        return Status::kNotSupported;
    }
    Node* directory = nullptr;
    status = (flags & kMountCreatePath) != 0 ? make_directories(path, directory)
                                             : lookup(path, directory);
    if (status != Status::kOk) {
        return status;
    }
    if (directory->type() != NodeType::kDirectory) {
        return Status::kNotDirectory;
    }
    FileSystem* fs = nullptr;
    fat32::MountOptions options;
    options.m_read_only = (flags & kMountReadOnly) != 0;
    if (status = fat32::mount(id, options, fs); status != Status::kOk) {
        log::warn("fs: %s: FAT32 mount failed: %s", device, status_name(status));
        return status;
    }
    MountPolicy policy;
    policy.m_read_only = options.m_read_only;
    if (status = mount(path, *fs, policy); status != Status::kOk) {
        static_cast<void>(fs->unmount());
        return status;
    }
    log_mounted(*fs, path);
    return Status::kOk;
}

Status unmount_path(lib::StringView path) {
    const VfsGuard guard;
    const MountPolicy policy = policy_of(path);
    FileSystem* fs = nullptr;
    if (const Status status = unmount(path, fs); status != Status::kOk) {
        return status;
    }
    lib::FixedString<storage::kMaxNameLength> device;
    device.append(fs->source());
    if (const Status status = fs->unmount(); status != Status::kOk) {
        // Still mounted as far as the file system goes: put it back.
        static_cast<void>(mount(path, *fs, policy));
        log::warn("fs: %s: unmount from %s failed: %s", device.view(), path, status_name(status));
        return status;
    }
    log::info("fs: %s: unmounted from %s", device.view(), path);
    return Status::kOk;
}

Status sync_all(bool invalidate) {
    const VfsGuard guard;
    Status result = Status::kOk;
    MountPoint point;
    for (size_t i = 0; mount_at(i, point); ++i) {
        const Status status =
            invalidate ? point.m_fs->invalidate_caches() : point.m_fs->sync();
        if (status != Status::kOk) {
            log::warn("fs: %s: sync failed: %s", point.m_fs->source(), status_name(status));
            if (result == Status::kOk) {
                result = status;
            }
        }
    }
    return result;
}

size_t mount_all() {
    const VfsGuard guard;
    Node* directory = nullptr;
    if (const Status status = make_directories(kMountRoot, directory); status != Status::kOk) {
        log::warn("fs: cannot create %s: %s; no volume mounted", kMountRoot, status_name(status));
        return 0;
    }
    size_t mounted = 0;
    size_t probed = 0;
    io::DeviceInfo info;
    for (size_t i = 0; io::device_at(i, info); ++i) {
        // Mounted by an earlier call: since ROADMAP 11.10 this runs again for
        // the disks of the PCI storage drivers and after an attach.
        char existing[kMaxPath + 1] = {};
        size_t existing_length = 0;
        if (device_mount_point(info.m_name.view(), existing, existing_length)) {
            continue;
        }
        Detection found;
        ++probed;
        if (detect(info.m_id, found) != Status::kOk || found.m_kind == FsKind::kNone) {
            continue;
        }
        lib::FixedString<kMaxPath> path;
        path.append(kMountRoot);
        path.append("/");
        path.append(info.m_name.view());
        // A read-only device (VIRTIO_BLK_F_RO, "ataro") is mounted read-only.
        const uint32_t flags =
            kMountCreatePath |
            ((info.m_capabilities & drivers::block::kCapabilityWrite) == 0 ? kMountReadOnly : 0);
        if (const Status status = mount_device(info.m_name.view(), path.view(), flags);
            status != Status::kOk) {
            log::warn("fs: %s: not mounted on %s: %s", info.m_name.view(), path.view(),
                      status_name(status));
            continue;
        }
        ++mounted;
    }
    log::info("fs: %u devices probed, %u FAT32 volumes mounted under %s", probed, mounted,
              kMountRoot);
    return mounted;
}

}  // namespace valk::fs
