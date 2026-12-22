#pragma once

// Mounting block devices (ROADMAP 9.4, ARCHITECTURE.md §8): the step between
// the storage registry (storage/registry.hpp, storage/io.hpp) and the VFS
// (fs/vfs.hpp). It recognizes the file system on a device (FAT32 is the
// only disk file system so far, fs/fat32.hpp), mounts it on a directory and
// takes it off again. The VFS itself knows nothing of devices, and the
// FAT32 driver nothing of paths.
//
// Each call takes the VFS lock itself (recursive, so a caller may hold it).
// Not in interrupt context.

#include <stddef.h>
#include <stdint.h>

#include "fs/fat32.hpp"
#include "fs/node.hpp"
#include "fs/path.hpp"
#include "lib/string_view.hpp"
#include "storage/registry.hpp"

namespace valk::fs {

enum class FsKind : uint8_t {
    kNone,   // nothing this kernel recognizes
    kFat32,
};

[[nodiscard]] constexpr lib::StringView fs_kind_name(FsKind kind) {
    switch (kind) {
    case FsKind::kNone:
        return "none";
    case FsKind::kFat32:
        return "fat32";
    }
    return "unknown";
}

// What detect() found on a device.
struct Detection {
    FsKind m_kind = FsKind::kNone;
    fat32::Probe m_fat32;  // the FAT32 probe's findings, whatever the result
};

// Recognizes the file system on device `id`. kOk (out.m_kind), kNotFound
// (no such device), kIoError (sector 0 unreadable).
[[nodiscard]] Status detect(storage::DeviceId id, Detection& out);

inline constexpr uint32_t kMountReadOnly = 1u << 0;
// The mount point's directory and its parents are created if missing.
inline constexpr uint32_t kMountCreatePath = 1u << 1;

// Mounts the file system on the device called `device` (ata0p1) on `path`,
// a normalized path. kNotFound (no such device, or no such directory),
// kNotSupported (no file system it recognizes), kBusy (the device is
// mounted already, or `path` is a mount point), the driver's errors.
[[nodiscard]] Status mount_device(lib::StringView device, lib::StringView path, uint32_t flags);

// Unmounts the file system mounted on `path`: syncs it and gives the device
// back. kNotFound if `path` is not a mount point; kBusy if another is
// mounted inside it; a sync failure leaves it mounted. Whether files of it
// are still open is the caller's business (the file services check).
[[nodiscard]] Status unmount_path(lib::StringView path);

// The mount point of the device called `device`, if it is mounted.
[[nodiscard]] bool device_mount_point(lib::StringView device, char (&path)[kMaxPath + 1],
                                      size_t& length);

// Writes out every mounted file system (FileSystem::sync()); with
// `invalidate`, also drops their caches (FileSystem::invalidate_caches()).
// The first failure is returned, after the others were tried. ROADMAP 9.5.
[[nodiscard]] Status sync_all(bool invalidate);

// At boot, after the partition scan and the root file system: creates
// /mnt and mounts every FAT32 volume of a registered device on
// /mnt/<device>, logging each one; read-only if the device is. Devices
// mounted already are left as they are, so it runs again for disks that came
// later (ROADMAP 11.10: the PCI storage drivers, an attach). Returns how many
// it mounted.
size_t mount_all();

}  // namespace valk::fs
