// The shell's mount commands (ROADMAP 9.4, 9.5): mount lists the mounted
// file systems or mounts a disk's FAT32 volume, umount takes one off, df
// shows their size and free space, sync writes them out (and with -i drops
// their caches). Through the system service API (sys/fs.hpp).

#include <stddef.h>
#include <stdint.h>

#include "commands.hpp"
#include "lib/fixed_string.hpp"
#include "lib/string_view.hpp"
#include "sys/console.hpp"
#include "sys/fs.hpp"
#include "sys/types.hpp"

namespace valk::shell {

namespace {

// "<command>: <subject>: <text>" in red, for answers a status names badly.
void report_text(lib::StringView command, lib::StringView subject, lib::StringView text) {
    sys::set_color(sys::Color::kLightRed);
    sys::print("%s: %s: %s\n", command, subject, text);
    sys::set_color(sys::Color::kLightGray);
}

void list_mounts() {
    sys::MountInfo info;
    for (size_t i = 0; sys::mount_info(i, info) == sys::Status::kOk; ++i) {
        const lib::StringView device{info.m_device};
        sys::print("%-8s on ", device.empty() ? lib::StringView{"none"} : device);
        sys::set_color(sys::Color::kLightBlue);
        sys::print("%s", lib::StringView{info.m_path});
        sys::set_color(sys::Color::kLightGray);
        sys::print(" type %s (%s", lib::StringView{info.m_type},
                   info.m_read_only ? "ro" : "rw");
        if (info.m_label[0] != '\0') {
            sys::print(", label %s", lib::StringView{info.m_label});
        }
        sys::print(")\n");
    }
}

}  // namespace

void run_mount(const Arguments& args) {
    size_t first = 1;
    uint32_t flags = 0;
    if (args.size() > 1 && args[1] == "-r") {
        flags = sys::kMountReadOnly;
        first = 2;
    }
    if (args.size() == 1) {
        list_mounts();
        return;
    }
    if (args.size() <= first || args.size() > first + 2) {
        report("mount", "usage: mount [-r] <device> [directory]");
        return;
    }
    const lib::StringView device = args[first];
    lib::FixedString<sys::kMaxPath> path;
    if (args.size() == first + 2) {
        path.append(args[first + 1]);
    } else {
        path.append("/mnt/");
        path.append(device);
    }
    if (const sys::Status status = sys::mount(device, path.view(), flags);
        status != sys::Status::kOk) {
        if (status == sys::Status::kUnsupported) {
            report_text("mount", device, "no file system recognized (FAT32 only)");
        } else if (status == sys::Status::kNotFound) {
            report_text("mount", device, "no such device or directory");
        } else {
            report("mount", device, status);
        }
        return;
    }
    sys::print("%s mounted on %s\n", device, path.view());
}

void run_umount(const Arguments& args) {
    if (args.size() != 2) {
        report("umount", "usage: umount <directory>");
        return;
    }
    if (const sys::Status status = sys::unmount(args[1]); status != sys::Status::kOk) {
        report("umount", args[1], status);
    }
}

void run_df(const Arguments& /*args*/) {
    sys::print("Filesystem  Type      1K-blocks       Used  Available Use%% Mounted on\n");
    sys::MountInfo info;
    for (size_t i = 0; sys::mount_info(i, info) == sys::Status::kOk; ++i) {
        const lib::StringView device{info.m_device};
        sys::print("%-10s  %-6s", device.empty() ? lib::StringView{"none"} : device,
                   lib::StringView{info.m_type});
        if (info.m_has_capacity) {
            const uint64_t percent =
                info.m_total_bytes == 0
                    ? 0
                    : (info.m_used_bytes * 100 + info.m_total_bytes - 1) / info.m_total_bytes;
            sys::print(" %11u %10u %10u %3u%% ", info.m_total_bytes >> 10,
                       info.m_used_bytes >> 10, info.m_free_bytes >> 10, percent);
        } else {
            sys::print(" %11s %10u %10s %4s ", lib::StringView{"-"}, info.m_used_bytes >> 10,
                       lib::StringView{"-"}, lib::StringView{"-"});
        }
        sys::print("%s\n", lib::StringView{info.m_path});
    }
}

void run_sync(const Arguments& args) {
    size_t first = 1;
    uint32_t flags = 0;
    if (args.size() > 1 && args[1] == "-i") {
        flags = sys::kSyncInvalidate;
        first = 2;
    }
    if (args.size() != first) {
        report("sync", "usage: sync [-i]");
        return;
    }
    if (const sys::Status status = sys::sync(flags); status != sys::Status::kOk) {
        report("sync", "mounted file systems", status);
    }
}

}  // namespace valk::shell
