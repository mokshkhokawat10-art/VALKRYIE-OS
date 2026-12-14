// The FAT32 demonstration runner (ROADMAP 9.4, storage/demos.hpp). It uses
// public interfaces only: the file services (sys/fs.hpp), as the shell does;
// the VFS, the mount layer and the FAT32 driver's diagnostics (fs/vfs.hpp,
// fs/mounts.hpp, fs/fat32.hpp); and the storage I/O manager, to read raw
// sectors around and inside the volumes.
//
// It writes only to a disk whose sector 0 begins with the FAT32 development
// disk's signature (`make fat-disk`), and there only through the file
// system: into /demo on partition 1 (VALKFAT32), and FULLTEST.BIN on
// partition 2 (VALKFULL), which it deletes again. The MBR, the gap before
// partition 1, partition 3 and the sectors after it are only read, and must
// still hold their markers at the end.

#include <stddef.h>
#include <stdint.h>

#include "core/log.hpp"
#include "drivers/block_device.hpp"
#include "fs/fat32.hpp"
#include "fs/fat32_format.hpp"
#include "fs/filesystem.hpp"
#include "fs/mounts.hpp"
#include "fs/node.hpp"
#include "fs/path.hpp"
#include "fs/vfs.hpp"
#include "lib/bytes.hpp"
#include "lib/fixed_string.hpp"
#include "lib/format.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "memory/heap.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"
#include "storage/demos.hpp"
#include "storage/io.hpp"
#include "storage/registry.hpp"
#include "sys/fs.hpp"
#include "sys/types.hpp"
#include "time/timer.hpp"

namespace valk::storage {

namespace {

namespace fat32 = fs::fat32;
using lib::Span;
using lib::StringView;
using Path = lib::FixedString<fs::kMaxPath>;

// What scripts/make-fat-disk.sh writes.
constexpr StringView kDiskSignature = "VALKRYIE-FAT-DISK v1";
constexpr uint64_t kDiskSectors = 262144;
constexpr uint64_t kP1Start = 2048;
constexpr uint64_t kP1Sectors = 163840;
constexpr uint64_t kP2Start = 165888;
constexpr uint64_t kP3Start = 235520;
constexpr uint64_t kP3Sectors = 8192;
constexpr uint64_t kTailSector = kP3Start + kP3Sectors;
constexpr uint32_t kSector = 512;
constexpr StringView kReadme =
    "VALKRYIE OS FAT32 development disk (ROADMAP 9.4).\nThis file was written by mtools when "
    "the image was made.\n";
constexpr StringView kHello = "hello from mtools\n";
constexpr StringView kLongName = "Long File Name Example.txt";
constexpr StringView kLongText = "A file with a long name: 26 characters, spaces included.\n";
constexpr StringView kDeepText = "three directories down\n";
constexpr uint32_t kHostLines = 1200;  // LINES.TXT: "VALKRYIE FAT32 line 00001" ...
constexpr uint32_t kManyFiles = 40;    // many/file01.txt ... file40.txt

// Where the demonstration mounts partition 1, and its own files there.
constexpr StringView kFat = "/mnt/fat";
constexpr StringView kReadOnly = "/mnt/full-ro";
constexpr uint32_t kPatternLines = 1500;  // PATTERN.TXT: "run <n> line 00001" ...
constexpr uint32_t kStressFiles = 40;
constexpr size_t kBufferBytes = 64 * 1024;

// ---- Checks --------------------------------------------------------------------------

struct Demo {
    size_t m_cases = 0;
    size_t m_passed = 0;
    DeviceId m_disk = kNoDevice;
    DeviceId m_p1 = kNoDevice;
    DeviceId m_p2 = kNoDevice;
    DeviceId m_p3 = kNoDevice;
    DeviceName m_disk_name;
    DeviceName m_p1_name;
    DeviceName m_p2_name;
    DeviceName m_p3_name;
    Path m_p1_boot;  // /mnt/ata0p1: where the boot mounted it
    Path m_p2_boot;
    char* m_a = nullptr;  // kBufferBytes each
    char* m_b = nullptr;
    uint32_t m_run = 1;   // this boot's run number
};

template <typename... Args>
void check(Demo& demo, bool ok, lib::FormatString<Args...> format, const Args&... args) {
    lib::FixedString<120> text;
    text.format(format, args...);
    ++demo.m_cases;
    if (ok) {
        ++demo.m_passed;
        log::info("fat-demo: [ok]   %s", text.view());
    } else {
        log::warn("fat-demo: [FAIL] %s", text.view());
    }
}

template <typename... Args>
void expect(Demo& demo, sys::Status got, sys::Status expected, lib::FormatString<Args...> format,
            const Args&... args) {
    lib::FixedString<100> text;
    text.format(format, args...);
    ++demo.m_cases;
    if (got == expected) {
        ++demo.m_passed;
        log::info("fat-demo: [ok]   %s: %s", text.view(), sys::status_name(got));
    } else {
        log::warn("fat-demo: [FAIL] %s: %s, expected %s", text.view(), sys::status_name(got),
                  sys::status_name(expected));
    }
}

template <typename... Args>
void expect_fs(Demo& demo, fs::Status got, fs::Status expected, lib::FormatString<Args...> format,
               const Args&... args) {
    lib::FixedString<100> text;
    text.format(format, args...);
    ++demo.m_cases;
    if (got == expected) {
        ++demo.m_passed;
        log::info("fat-demo: [ok]   %s: %s", text.view(), fs::status_name(got));
    } else {
        log::warn("fat-demo: [FAIL] %s: %s, expected %s", text.view(), fs::status_name(got),
                  fs::status_name(expected));
    }
}

Path join(StringView base, StringView name) {
    Path path;
    path.append(base);
    if (!name.empty()) {
        path.append("/");
        path.append(name);
    }
    return path;
}

bool starts_with(Span<const uint8_t> bytes, StringView text) {
    return bytes.size() >= text.size() && memcmp(bytes.data(), text.data(), text.size()) == 0;
}

// ---- Files through the file services ------------------------------------------------

// Writes `data` to `path` in pieces of `chunk` bytes: a new or emptied file,
// or appended to it.
sys::Status put_file(StringView path, StringView data, size_t chunk, bool append = false) {
    sys::Handle handle = 0;
    const uint32_t flags = sys::kOpenWrite | sys::kOpenCreate |
                           (append ? sys::kOpenAppend : sys::kOpenTruncate);
    if (const sys::Status status = sys::open(path, flags, handle); status != sys::Status::kOk) {
        return status;
    }
    sys::Status status = sys::Status::kOk;
    for (size_t done = 0; done < data.size();) {
        const size_t piece = data.size() - done < chunk ? data.size() - done : chunk;
        size_t written = 0;
        status = sys::write(handle, data.substr(done, piece), written);
        if (status != sys::Status::kOk) {
            break;
        }
        if (written != piece) {
            status = sys::Status::kIoError;
            break;
        }
        done += piece;
    }
    static_cast<void>(sys::close(handle));
    return status;
}

// Reads all of `path` into `out` in pieces of `chunk` bytes.
sys::Status get_file(StringView path, Span<char> out, size_t chunk, size_t& size) {
    size = 0;
    sys::Handle handle = 0;
    if (const sys::Status status = sys::open(path, sys::kOpenRead, handle);
        status != sys::Status::kOk) {
        return status;
    }
    sys::Status status = sys::Status::kOk;
    for (;;) {
        const size_t room = out.size() - size;
        if (room == 0) {
            break;
        }
        size_t count = 0;
        status = sys::read(handle, out.subspan(size, room < chunk ? room : chunk), count);
        if (status != sys::Status::kOk || count == 0) {
            break;
        }
        size += count;
    }
    static_cast<void>(sys::close(handle));
    return status;
}

bool file_is(StringView path, StringView expected, char* buffer, size_t chunk) {
    size_t size = 0;
    return get_file(path, Span<char>{buffer, kBufferBytes}, chunk, size) == sys::Status::kOk &&
           StringView{buffer, size} == expected;
}

uint64_t size_of(StringView path) {
    sys::FileStat stat;
    return sys::stat(path, stat) == sys::Status::kOk ? stat.m_size : ~uint64_t{0};
}

uint64_t id_of(StringView path) {
    sys::FileStat stat;
    return sys::stat(path, stat) == sys::Status::kOk ? stat.m_id : 0;
}

// mtools' LINES.TXT: seq -f 'VALKRYIE FAT32 line %05g' 1 count.
size_t host_lines(char* out, uint32_t count) {
    size_t size = 0;
    for (uint32_t line = 1; line <= count; ++line) {
        lib::FixedString<40> text;
        text.format("VALKRYIE FAT32 line %05u\n", line);
        memcpy(out + size, text.view().data(), text.size());
        size += text.size();
    }
    return size;
}

// PATTERN.TXT of run `run`: "run <run> line 00001" ...
size_t run_lines(char* out, uint32_t run, uint32_t count) {
    size_t size = 0;
    for (uint32_t line = 1; line <= count; ++line) {
        lib::FixedString<40> text;
        text.format("run %u line %05u\n", run, line);
        memcpy(out + size, text.view().data(), text.size());
        size += text.size();
    }
    return size;
}

// ---- The mounted volumes ---------------------------------------------------------------

bool volume(StringView mount, fat32::VolumeInfo& out) {
    const fs::VfsGuard guard;
    fs::FileSystem* const fs = fs::mounted_at(mount);
    return fs != nullptr && fat32::volume_info(*fs, out);
}

uint32_t free_clusters(StringView mount) {
    fat32::VolumeInfo info;
    return volume(mount, info) ? info.m_free_clusters : ~uint32_t{0};
}

fs::Status chain(StringView path, fat32::ChainInfo& out) {
    const fs::VfsGuard guard;
    fs::Node* node = nullptr;
    if (const fs::Status status = fs::lookup(path, node); status != fs::Status::kOk) {
        return status;
    }
    return fat32::chain_info(*node, out);
}

uint32_t clusters_for(uint64_t bytes, uint32_t cluster_bytes) {
    return static_cast<uint32_t>((bytes + cluster_bytes - 1) / cluster_bytes);
}

// Removes `path` and everything below it (at most `depth` levels).
sys::Status remove_tree(StringView path, uint32_t depth) {
    sys::FileStat stat;
    if (const sys::Status status = sys::stat(path, stat); status != sys::Status::kOk) {
        return status;
    }
    if (stat.m_type == sys::FileType::kDirectory) {
        if (depth == 0) {
            return sys::Status::kBusy;
        }
        for (;;) {
            sys::Handle handle = 0;
            if (const sys::Status status = sys::open(path, sys::kOpenRead, handle);
                status != sys::Status::kOk) {
                return status;
            }
            sys::DirEntry entry;
            const sys::Status listed = sys::read_dir(handle, 0, entry);
            static_cast<void>(sys::close(handle));
            if (listed == sys::Status::kNotFound) {
                break;
            }
            if (listed != sys::Status::kOk) {
                return listed;
            }
            const Path child = join(path, StringView{entry.m_name});
            if (const sys::Status status = remove_tree(child.view(), depth - 1);
                status != sys::Status::kOk) {
                return status;
            }
        }
    }
    return sys::remove(path);
}

// ---- 1. Detection ------------------------------------------------------------------------

void part_detection(Demo& demo) {
    log::info("fat-demo: 1. detection: the file system on each block device");
    io::DeviceInfo info;
    for (size_t i = 0; io::device_at(i, info); ++i) {
        fs::Detection found;
        const fs::Status status = fs::detect(info.m_id, found);
        if (status != fs::Status::kOk) {
            log::info("fat-demo:   %s: unreadable: %s", info.m_name.view(),
                      fs::status_name(status));
            continue;
        }
        if (found.m_kind == fs::FsKind::kFat32) {
            const fat32::BootSector& boot = found.m_fat32.m_boot;
            log::info("fat-demo:   %s: FAT32, label \"%s\", %u clusters of %u bytes, %u sectors",
                      info.m_name.view(), boot.label(), boot.m_cluster_count,
                      boot.cluster_bytes(), boot.m_total_sectors);
        } else {
            log::info("fat-demo:   %s: no file system recognized (%s)", info.m_name.view(),
                      fat32::boot_check_name(found.m_fat32.m_check));
        }
        // The FAT32 development disk: sector 0 carries its signature.
        uint8_t head[32] = {};
        if (!info.is_partition() && demo.m_disk == kNoDevice &&
            io::read_bytes(info.m_id, 0, Span<uint8_t>{head}).ok() &&
            starts_with(Span<const uint8_t>{head}, kDiskSignature)) {
            demo.m_disk = info.m_id;
            demo.m_disk_name = info.m_name;
        }
    }
    if (demo.m_disk == kNoDevice) {
        log::warn("fat-demo: no disk carries the signature \"%s\" (make fat-disk; make "
                  "run-fat-disk): only detection runs",
                  kDiskSignature);
        return;
    }
    const auto find_part = [&](uint32_t slot, DeviceId& id, DeviceName& name) {
        lib::FixedString<16> wanted;
        wanted.format("%sp%u", demo.m_disk_name.view(), slot);
        if (io::find(wanted.view(), id) == io::Status::kOk) {
            name.append(wanted.view());
        }
    };
    find_part(1, demo.m_p1, demo.m_p1_name);
    find_part(2, demo.m_p2, demo.m_p2_name);
    find_part(3, demo.m_p3, demo.m_p3_name);
    check(demo, demo.m_p1 != kNoDevice && demo.m_p2 != kNoDevice && demo.m_p3 != kNoDevice,
          "the FAT32 development disk is %s, its partitions %s, %s, %s", demo.m_disk_name.view(),
          demo.m_p1_name.view(), demo.m_p2_name.view(), demo.m_p3_name.view());
    if (demo.m_p1 == kNoDevice || demo.m_p2 == kNoDevice || demo.m_p3 == kNoDevice) {
        demo.m_disk = kNoDevice;
        return;
    }
    // Each answer before its check: the message's arguments are evaluated
    // before check() runs, in no particular order.
    const auto detected = [](DeviceId id, fs::FsKind kind, fs::Detection& out) {
        return fs::detect(id, out) == fs::Status::kOk && out.m_kind == kind;
    };
    fs::Detection disk;
    const bool disk_ok = detected(demo.m_disk, fs::FsKind::kNone, disk);
    check(demo, disk_ok, "%s (the whole disk, an MBR) is not taken for FAT32: %s",
          demo.m_disk_name.view(), fat32::boot_check_name(disk.m_fat32.m_check));
    fs::Detection p1;
    const bool p1_ok =
        detected(demo.m_p1, fs::FsKind::kFat32, p1) && p1.m_fat32.m_boot.label() == "VALKFAT32";
    check(demo, p1_ok, "%s holds FAT32 \"%s\"", demo.m_p1_name.view(), p1.m_fat32.m_boot.label());
    fs::Detection p2;
    const bool p2_ok =
        detected(demo.m_p2, fs::FsKind::kFat32, p2) && p2.m_fat32.m_boot.label() == "VALKFULL";
    check(demo, p2_ok, "%s holds FAT32 \"%s\"", demo.m_p2_name.view(), p2.m_fat32.m_boot.label());
    fs::Detection p3;
    const bool p3_ok = detected(demo.m_p3, fs::FsKind::kNone, p3);
    check(demo, p3_ok, "%s (type 0x83, markers only) holds no FAT32: %s", demo.m_p3_name.view(),
          fat32::boot_check_name(p3.m_fat32.m_check));
    demo.m_p1_boot = join("/mnt", demo.m_p1_name.view());
    demo.m_p2_boot = join("/mnt", demo.m_p2_name.view());
}

// ---- 2. Geometry, FSInfo, the FAT -------------------------------------------------------

void part_geometry(Demo& demo) {
    log::info("fat-demo: 2. boot sector, BPB, FSInfo and FAT of %s", demo.m_p1_name.view());
    fat32::Probe probe;
    check(demo, fat32::probe(demo.m_p1, probe) == fs::Status::kOk, "probe %s",
          demo.m_p1_name.view());
    const fat32::BootSector& b = probe.m_boot;
    check(demo, b.m_bytes_per_sector == 512 && b.m_sectors_per_cluster == 2 &&
                    b.m_reserved_sectors == 32 && b.m_fat_count == 2 && b.m_fat_sectors == 635,
          "BPB: %u bytes/sector, %u sectors/cluster, %u reserved, %u FATs of %u sectors",
          b.m_bytes_per_sector, b.m_sectors_per_cluster, b.m_reserved_sectors, b.m_fat_count,
          b.m_fat_sectors);
    check(demo, b.m_total_sectors == kP1Sectors && b.m_hidden_sectors == kP1Start &&
                    probe.m_device_sectors == kP1Sectors,
          "volume: %u sectors = the partition's %u; hidden sectors %u = its start on the disk",
          b.m_total_sectors, probe.m_device_sectors, b.m_hidden_sectors);
    check(demo,
          b.m_root_cluster == 2 && b.m_cluster_count == 81269 && b.m_first_data_sector == 1302,
          "root cluster %u; %u data clusters from sector %u (FAT32: at least 65525)",
          b.m_root_cluster, b.m_cluster_count, b.m_first_data_sector);
    check(demo, b.m_fsinfo_sector == 1 && b.m_backup_boot_sector == 6 && b.m_mirrored &&
                    b.m_has_volume_id && b.m_volume_id == 0x56414C31,
          "FSInfo in sector %u, backup boot sector %u, FATs mirrored, volume id %X",
          b.m_fsinfo_sector, b.m_backup_boot_sector, b.m_volume_id);

    fat32::VolumeInfo info;
    if (!volume(demo.m_p1_boot.view(), info)) {
        check(demo, false, "%s mounted at boot on %s", demo.m_p1_name.view(),
              demo.m_p1_boot.view());
        return;
    }
    check(demo, true, "%s mounted at boot on %s", demo.m_p1_name.view(), demo.m_p1_boot.view());
    check(demo, info.m_fsinfo.m_valid && info.m_fsinfo.m_free_count == info.m_free_at_mount,
          "FSInfo valid; its free count %u = the FAT scan's %u", info.m_fsinfo.m_free_count,
          info.m_free_at_mount);
    check(demo, (info.m_fat0 & 0xFF) == 0xF8 && info.m_fat1 >= fat32::kEndOfChainMin &&
                    info.m_bad_clusters == 0,
          "FAT[0] = %X (media F8), FAT[1] = %X, %u bad clusters", info.m_fat0, info.m_fat1,
          info.m_bad_clusters);
    fat32::VolumeInfo full;
    const bool full_ok = volume(demo.m_p2_boot.view(), full);
    check(demo,
          full_ok && full.m_boot.m_cluster_count == 68528 && full.m_boot.cluster_bytes() == 512,
          "%s: %u clusters of %u bytes, %u free", demo.m_p2_name.view(),
          full.m_boot.m_cluster_count, full.m_boot.cluster_bytes(), full.m_free_clusters);
}

// ---- 3. Mounting ---------------------------------------------------------------------------

void part_mounts(Demo& demo) {
    log::info("fat-demo: 3. mount and unmount");
    const StringView p1 = demo.m_p1_name.view();
    expect(demo, sys::unmount(demo.m_p1_boot.view()), sys::Status::kOk, "umount %s",
           demo.m_p1_boot.view());
    sys::FileStat stat;
    expect(demo, sys::stat(join(demo.m_p1_boot.view(), "README.TXT").view(), stat),
           sys::Status::kNotFound, "%s/README.TXT after the unmount", demo.m_p1_boot.view());
    expect(demo, sys::mount(p1, kFat, 0), sys::Status::kOk, "mount %s %s", p1, kFat);
    expect(demo, sys::mount(p1, "/mnt/again", 0), sys::Status::kBusy, "mount %s again", p1);
    expect(demo, sys::mount(demo.m_p3_name.view(), "/mnt/p3", 0), sys::Status::kUnsupported,
           "mount %s (no file system)", demo.m_p3_name.view());
    expect(demo, sys::mount(demo.m_disk_name.view(), "/mnt/disk", 0), sys::Status::kUnsupported,
           "mount %s (the whole disk)", demo.m_disk_name.view());
    expect(demo, sys::mount("nosuch0", "/mnt/nosuch", 0), sys::Status::kNotFound,
           "mount nosuch0");
    expect(demo, sys::unmount("/mnt"), sys::Status::kNotFound, "umount /mnt (not a mount point)");
    expect(demo, sys::remove(kFat), sys::Status::kBusy, "rm %s (a mount point)", kFat);

    sys::Handle handle = 0;
    expect(demo, sys::open(join(kFat, "README.TXT").view(), sys::kOpenRead, handle),
           sys::Status::kOk, "open %s/README.TXT", kFat);
    expect(demo, sys::unmount(kFat), sys::Status::kBusy, "umount %s with a file open", kFat);
    static_cast<void>(sys::close(handle));

    char here[sys::kMaxPath + 1] = {};
    size_t here_length = 0;
    static_cast<void>(sys::current_directory(Span<char>{here, sys::kMaxPath}, here_length));
    const Path docs = join(kFat, "docs");
    if (sys::change_directory(docs.view()) == sys::Status::kOk) {
        expect(demo, sys::unmount(kFat), sys::Status::kBusy, "umount %s with the current "
               "directory inside it", kFat);
        static_cast<void>(sys::change_directory(StringView{here, here_length}));
    } else {
        check(demo, false, "cd %s", docs.view());
    }
    fat32::VolumeInfo info;
    check(demo, volume(kFat, info) && info.m_stats.m_nodes >= 1,
          "%s: %u node objects so far (the root included)", kFat, info.m_stats.m_nodes);
}

// ---- 4. Files mtools wrote ---------------------------------------------------------------

void part_host_files(Demo& demo) {
    log::info("fat-demo: 4. reading what mtools wrote: short and long names, nested and "
              "multi-cluster files");
    char* const buffer = demo.m_a;
    const Path readme = join(kFat, "README.TXT");
    check(demo,
          size_of(readme.view()) == kReadme.size() && file_is(readme.view(), kReadme, buffer, 64),
          "%s: %u bytes, as mtools wrote them", readme.view(), size_of(readme.view()));
    const Path hello = join(kFat, "hello.txt");
    check(demo, file_is(hello.view(), kHello, buffer, 7) &&
                    id_of(hello.view()) == id_of(join(kFat, "HELLO.TXT").view()),
          "hello.txt (a short name with lower-case flags) = HELLO.TXT: \"hello from mtools\"");
    const Path long_name = join(kFat, kLongName);
    check(demo, file_is(long_name.view(), kLongText, buffer, 256),
          "\"%s\" (long name entries) read", kLongName);
    check(demo, id_of(long_name.view()) != 0 &&
                    id_of(long_name.view()) == id_of(join(kFat, "LONGFI~1.TXT").view()) &&
                    id_of(long_name.view()) ==
                        id_of(join(kFat, "long FILE name EXAMPLE.TXT").view()),
          "the same file as LONGFI~1.TXT (its short name) and in another case");
    const Path deep = join(kFat, "docs/nested/deep/path.txt");
    check(demo, file_is(deep.view(), kDeepText, buffer, 512), "%s", deep.view());

    const size_t expected = host_lines(demo.m_b, kHostLines);
    const Path lines = join(kFat, "LINES.TXT");
    size_t size = 0;
    const uint64_t start = timer::uptime_ms();
    const sys::Status read =
        get_file(lines.view(), Span<char>{buffer, kBufferBytes}, 777, size);
    const uint64_t took = timer::uptime_ms() - start;
    check(demo, read == sys::Status::kOk && size == expected && memcmp(buffer, demo.m_b, size) == 0,
          "LINES.TXT: %u bytes in 777-byte reads (%u ms), all %u lines right", size, took,
          kHostLines);
    fat32::ChainInfo info;
    check(demo, chain(lines.view(), info) == fs::Status::kOk && info.m_clusters == 31,
          "LINES.TXT's chain: %u clusters from %u to %u", info.m_clusters, info.m_first_cluster,
          info.m_last_cluster);
    const Path empty = join(kFat, "EMPTY.DAT");
    check(demo, size_of(empty.view()) == 0 && file_is(empty.view(), "", buffer, 64) &&
                    chain(empty.view(), info) == fs::Status::kOk && info.m_clusters == 0,
          "EMPTY.DAT: 0 bytes, no cluster");

    // The root in directory order, then many/ with 40 files over several clusters.
    constexpr StringView kRoot[] = {"README.TXT", "hello.txt", kLongName, "LINES.TXT",
                                    "EMPTY.DAT",  "docs",      "many"};
    sys::Handle handle = 0;
    bool in_order = sys::open(kFat, sys::kOpenRead, handle) == sys::Status::kOk;
    if (in_order) {
        sys::DirEntry entry;
        for (size_t i = 0; i < 7 && in_order; ++i) {
            in_order = sys::read_dir(handle, i, entry) == sys::Status::kOk &&
                       StringView{entry.m_name} == kRoot[i];
        }
        static_cast<void>(sys::close(handle));
    }
    check(demo, in_order, "the root lists README.TXT, hello.txt, \"%s\", LINES.TXT, EMPTY.DAT, "
          "docs, many first", kLongName);

    const Path many = join(kFat, "many");
    uint32_t listed = 0;
    bool names = sys::open(many.view(), sys::kOpenRead, handle) == sys::Status::kOk;
    if (names) {
        sys::DirEntry entry;
        while (sys::read_dir(handle, listed, entry) == sys::Status::kOk) {
            lib::FixedString<16> name;
            name.format("file%02u.txt", listed + 1);
            names = names && StringView{entry.m_name} == name.view() && entry.m_size == 8;
            ++listed;
        }
        static_cast<void>(sys::close(handle));
    }
    check(demo, names && listed == kManyFiles &&
                    chain(many.view(), info) == fs::Status::kOk && info.m_clusters >= 2,
          "many/: %u entries file01.txt-file40.txt in order, the directory in %u clusters",
          listed, info.m_clusters);
    check(demo, file_is(join(many.view(), "file40.txt").view(), "file 40\n", buffer, 64) &&
                    file_is(join(many.view(), "FILE07.TXT").view(), "file 07\n", buffer, 64),
          "many/file40.txt and many/FILE07.TXT read");
}

// ---- 5. The previous run --------------------------------------------------------------------

void part_previous_run(Demo& demo) {
    log::info("fat-demo: 5. persistence: the previous run's files in %s/demo", kFat);
    const Path record = join(kFat, "demo/RUN.TXT");
    size_t size = 0;
    if (get_file(record.view(), Span<char>{demo.m_a, 64}, 64, size) != sys::Status::kOk) {
        log::info("fat-demo:   no previous run recorded: this is the first");
        demo.m_run = 1;
        return;
    }
    uint32_t run = 0;
    const StringView text{demo.m_a, size};
    constexpr StringView kPrefix = "VALKRYIE fat-demo run ";
    bool ok = size > kPrefix.size() && text.substr(0, kPrefix.size()) == kPrefix;
    for (size_t i = kPrefix.size(); ok && i < size && text[i] != '\n'; ++i) {
        ok = text[i] >= '0' && text[i] <= '9';
        run = run * 10 + static_cast<uint32_t>(text[i] - '0');
    }
    check(demo, ok && run != 0, "the previous run's record: run %u", run);
    const size_t expected = run_lines(demo.m_b, run, kPatternLines);
    const Path pattern = join(kFat, "demo/PATTERN.TXT");
    check(demo, get_file(pattern.view(), Span<char>{demo.m_a, kBufferBytes}, 4096, size) ==
                        sys::Status::kOk &&
                    size == expected && memcmp(demo.m_a, demo.m_b, size) == 0,
          "run %u's PATTERN.TXT is intact: %u bytes, %u lines", run, size, kPatternLines);
    demo.m_run = ok ? run + 1 : 1;
}

// ---- 6. Directories and files ----------------------------------------------------------------

void part_files(Demo& demo) {
    log::info("fat-demo: 6. directories and files: create, write, append, truncate, remove");
    const Path dir = join(kFat, "demo");
    if (size_of(dir.view()) != ~uint64_t{0}) {
        expect(demo, remove_tree(dir.view(), 6), sys::Status::kOk, "rm -r %s (the last run's)",
               dir.view());
    }
    const uint32_t free_before = free_clusters(kFat);
    expect(demo, sys::make_directory(dir.view()), sys::Status::kOk, "mkdir %s", dir.view());
    expect(demo, sys::make_directory(dir.view()), sys::Status::kExists, "mkdir %s again",
           dir.view());
    expect(demo, sys::make_directory(join(kFat, "DEMO").view()), sys::Status::kExists,
           "mkdir %s/DEMO (names ignore case)", kFat);
    const Path c = join(dir.view(), "a/b/c");
    expect(demo, sys::make_directory(join(dir.view(), "a").view()), sys::Status::kOk,
           "mkdir demo/a");
    expect(demo, sys::make_directory(join(dir.view(), "a/b").view()), sys::Status::kOk,
           "mkdir demo/a/b");
    expect(demo, sys::make_directory(c.view()), sys::Status::kOk, "mkdir demo/a/b/c");
    expect(demo, put_file(join(c.view(), "deep.txt").view(), "four levels down\n", 64),
           sys::Status::kOk, "write demo/a/b/c/deep.txt");
    expect(demo, sys::remove(join(dir.view(), "a").view()), sys::Status::kNotEmpty,
           "rm demo/a (not empty)");

    // Names.
    constexpr StringView kNames[] = {"SHORT.TXT", "lower.txt",
                                     "A much longer name, with spaces.txt",
                                     "Long File Name 1.txt", "Long File Name 2.txt"};
    for (const StringView name : kNames) {
        expect(demo, put_file(join(dir.view(), name).view(), name, 64), sys::Status::kOk,
               "create \"%s\"", name);
    }
    check(demo, id_of(join(dir.view(), "LONGFI~1.TXT").view()) ==
                        id_of(join(dir.view(), "Long File Name 1.txt").view()) &&
                    id_of(join(dir.view(), "LONGFI~2.TXT").view()) ==
                        id_of(join(dir.view(), "Long File Name 2.txt").view()),
          "numeric tails: \"Long File Name 1.txt\" is LONGFI~1.TXT, \"...2.txt\" LONGFI~2.TXT");
    expect(demo, sys::create_file(join(dir.view(), "a:b").view()), sys::Status::kInvalidArgument,
           "create \"a:b\"");
    expect(demo, sys::create_file(join(dir.view(), "trailing.").view()),
           sys::Status::kInvalidArgument, "create \"trailing.\"");
    expect(demo, sys::create_file(join(dir.view(), "short.TXT").view()), sys::Status::kExists,
           "create \"short.TXT\" beside SHORT.TXT");
    expect(demo, sys::create_file(
                     join(dir.view(), "a name of sixty-four characters, one more than the VFS "
                                      "takes.txt").view()),
           sys::Status::kNameTooLong, "create a 64-character name");

    // A file over many clusters, written in pieces that cross sector and
    // cluster boundaries, then appended to, overwritten in place, truncated.
    const Path big = join(dir.view(), "Big pattern file.txt");
    const size_t bytes = run_lines(demo.m_b, demo.m_run, kPatternLines);
    uint64_t start = timer::uptime_ms();
    expect(demo, put_file(big.view(), StringView{demo.m_b, bytes}, 1000), sys::Status::kOk,
           "write %u bytes in 1000-byte pieces", bytes);
    const uint64_t write_ms = timer::uptime_ms() - start;
    size_t size = 0;
    start = timer::uptime_ms();
    const sys::Status read = get_file(big.view(), Span<char>{demo.m_a, kBufferBytes}, 4096, size);
    const uint64_t read_ms = timer::uptime_ms() - start;
    check(demo, read == sys::Status::kOk && size == bytes && memcmp(demo.m_a, demo.m_b, size) == 0,
          "read back %u bytes, equal (write %u ms, read %u ms)", size, write_ms, read_ms);
    fat32::ChainInfo info;
    check(demo, chain(big.view(), info) == fs::Status::kOk &&
                    info.m_clusters == clusters_for(bytes, 1024),
          "its chain: %u clusters of 1 KiB for %u bytes", info.m_clusters, bytes);

    constexpr StringView kTail = "appended line one\nappended line two\n";
    expect(demo, put_file(big.view(), kTail, 5, true), sys::Status::kOk,
           "append %u bytes in 5-byte pieces", kTail.size());
    memcpy(demo.m_b + bytes, kTail.data(), kTail.size());
    check(demo, get_file(big.view(), Span<char>{demo.m_a, kBufferBytes}, 4096, size) ==
                        sys::Status::kOk &&
                    size == bytes + kTail.size() && memcmp(demo.m_a, demo.m_b, size) == 0,
          "after the append: %u bytes, the old ones unchanged", size);

    sys::Handle handle = 0;
    size_t written = 0;
    const bool opened = sys::open(big.view(), sys::kOpenWrite, handle) == sys::Status::kOk;
    const bool wrote = opened && sys::write(handle, "OVERWRITTEN", written) == sys::Status::kOk;
    if (opened) {
        static_cast<void>(sys::close(handle));
    }
    memcpy(demo.m_b, "OVERWRITTEN", 11);
    check(demo, wrote && size_of(big.view()) == bytes + kTail.size() &&
                    get_file(big.view(), Span<char>{demo.m_a, kBufferBytes}, 4096, size) ==
                        sys::Status::kOk &&
                    memcmp(demo.m_a, demo.m_b, size) == 0,
          "11 bytes overwritten at offset 0, the size unchanged");

    const uint32_t free_full = free_clusters(kFat);
    const uint32_t had = clusters_for(bytes + kTail.size(), 1024);
    expect(demo, sys::truncate(big.view(), 5000), sys::Status::kOk, "truncate to 5000 bytes");
    check(demo, size_of(big.view()) == 5000 && chain(big.view(), info) == fs::Status::kOk &&
                    info.m_clusters == 5 &&
                    get_file(big.view(), Span<char>{demo.m_a, kBufferBytes}, 4096, size) ==
                        sys::Status::kOk &&
                    size == 5000 && memcmp(demo.m_a, demo.m_b, 5000) == 0,
          "5000 bytes in 5 clusters, the first 5000 unchanged");
    check(demo, free_clusters(kFat) == free_full + had - 5,
          "the %u clusters past 5000 bytes are free again (%u free)", had - 5,
          free_clusters(kFat));
    expect(demo, sys::truncate(big.view(), 6000), sys::Status::kInvalidArgument,
           "truncate to 6000 (longer)");
    expect(demo, sys::truncate(big.view(), 0), sys::Status::kOk, "truncate to 0");
    check(demo, size_of(big.view()) == 0 && chain(big.view(), info) == fs::Status::kOk &&
                    info.m_clusters == 0,
          "empty, no cluster left");

    // Remove: open files and non-empty directories refuse.
    expect(demo, sys::open(big.view(), sys::kOpenRead, handle), sys::Status::kOk, "open it");
    expect(demo, sys::remove(big.view()), sys::Status::kBusy, "rm while open");
    static_cast<void>(sys::close(handle));
    expect(demo, sys::remove(big.view()), sys::Status::kOk, "rm \"Big pattern file.txt\"");
    sys::FileStat stat;
    expect(demo, sys::stat(big.view(), stat), sys::Status::kNotFound, "stat after rm");
    expect(demo, sys::remove(join(c.view(), "deep.txt").view()), sys::Status::kOk,
           "rm demo/a/b/c/deep.txt");
    expect(demo, sys::remove(c.view()), sys::Status::kOk, "rm demo/a/b/c");
    expect(demo, sys::remove(join(dir.view(), "a/b").view()), sys::Status::kOk, "rm demo/a/b");
    expect(demo, sys::remove(join(dir.view(), "a").view()), sys::Status::kOk, "rm demo/a");

    // Many entries: the directory grows over several clusters.
    const Path stress = join(dir.view(), "stress");
    expect(demo, sys::make_directory(stress.view()), sys::Status::kOk, "mkdir demo/stress");
    bool all = true;
    for (uint32_t i = 1; i <= kStressFiles; ++i) {
        lib::FixedString<40> name;
        name.format("stress file %02u.txt", i);
        lib::FixedString<40> text;
        text.format("stress %u of run %u\n", i, demo.m_run);
        const Path path = join(stress.view(), name.view());
        all = all && put_file(path.view(), text.view(), 64) == sys::Status::kOk &&
              file_is(path.view(), text.view(), demo.m_a, 64);
    }
    check(demo, all && chain(stress.view(), info) == fs::Status::kOk && info.m_clusters >= 4,
          "%u files with long names written and read back; the directory has %u clusters",
          kStressFiles, info.m_clusters);
    all = true;
    for (uint32_t i = 1; i <= kStressFiles; ++i) {
        lib::FixedString<40> name;
        name.format("stress file %02u.txt", i);
        all = all && sys::remove(join(stress.view(), name.view()).view()) == sys::Status::kOk;
    }
    check(demo, all && size_of(stress.view()) == 0, "all %u removed: demo/stress is empty",
          kStressFiles);
    expect(demo, sys::remove(stress.view()), sys::Status::kOk, "rm demo/stress");
    for (const StringView name : kNames) {
        all = all && sys::remove(join(dir.view(), name).view()) == sys::Status::kOk;
    }
    expect(demo, all ? sys::remove(dir.view()) : sys::Status::kIoError, sys::Status::kOk,
           "rm the five named files and demo");
    check(demo, free_clusters(kFat) == free_before,
          "every cluster came back: %u free before, %u after", free_before, free_clusters(kFat));
}

// ---- 7. Two threads at once ------------------------------------------------------------------

struct Writer {
    Path m_path;
    uint32_t m_id = 0;
    sys::Status m_status = sys::Status::kOk;
    bool m_done = false;
};

void run_writer(void* arg) {
    auto* const writer = static_cast<Writer*>(arg);
    sys::Status status = sys::Status::kOk;
    sys::Handle handle = 0;
    status = sys::open(writer->m_path.view(),
                       sys::kOpenWrite | sys::kOpenCreate | sys::kOpenTruncate, handle);
    for (uint32_t line = 1; status == sys::Status::kOk && line <= 600; ++line) {
        lib::FixedString<40> text;
        text.format("writer %u line %05u\n", writer->m_id, line);
        size_t written = 0;
        status = sys::write(handle, text.view(), written);
        if (line % 50 == 0) {
            sched::yield();
        }
    }
    if (status == sys::Status::kOk || handle != 0) {
        static_cast<void>(sys::close(handle));
    }
    writer->m_status = status;
    __atomic_store_n(&writer->m_done, true, __ATOMIC_RELEASE);
}

void part_threads(Demo& demo) {
    log::info("fat-demo: 7. two threads writing two files on the volume at once");
    static_cast<void>(sys::make_directory(join(kFat, "demo").view()));
    Writer* writers[2] = {heap::create<Writer>(), heap::create<Writer>()};
    if (writers[0] == nullptr || writers[1] == nullptr) {
        heap::destroy(writers[0]);
        heap::destroy(writers[1]);
        check(demo, false, "memory for the writers");
        return;
    }
    bool started = true;
    for (uint32_t i = 0; i < 2; ++i) {
        writers[i]->m_id = i + 1;
        writers[i]->m_path.format("%s/demo/writer%u.txt", kFat, i + 1);
        sched::ThreadId thread = 0;
        lib::FixedString<16> name;
        name.format("fat-writer%u", i + 1);
        if (!sched::spawn(name.view(), &run_writer, writers[i], thread)) {
            started = false;
            writers[i]->m_done = true;
        }
    }
    const uint64_t deadline = timer::uptime_ms() + 60'000;
    while ((!__atomic_load_n(&writers[0]->m_done, __ATOMIC_ACQUIRE) ||
            !__atomic_load_n(&writers[1]->m_done, __ATOMIC_ACQUIRE)) &&
           timer::uptime_ms() < deadline) {
        sched::sleep_ms(20);
    }
    bool ok = started;
    for (uint32_t i = 0; i < 2; ++i) {
        size_t size = 0;
        size_t expected = 0;
        for (uint32_t line = 1; line <= 600; ++line) {
            lib::FixedString<40> text;
            text.format("writer %u line %05u\n", i + 1, line);
            memcpy(demo.m_b + expected, text.view().data(), text.size());
            expected += text.size();
        }
        const bool done = __atomic_load_n(&writers[i]->m_done, __ATOMIC_ACQUIRE);
        ok = ok && done && writers[i]->m_status == sys::Status::kOk &&
             get_file(writers[i]->m_path.view(), Span<char>{demo.m_a, kBufferBytes}, 4096, size) ==
                 sys::Status::kOk &&
             size == expected && memcmp(demo.m_a, demo.m_b, size) == 0;
        static_cast<void>(sys::remove(writers[i]->m_path.view()));
        if (done) {
            heap::destroy(writers[i]);  // a writer still running keeps its object
        }
    }
    check(demo, ok, "both files complete and in order (600 lines each, written line by line)");
}

// ---- 8. Errors: broken chains, a full volume, read-only mounts --------------------------

void part_errors(Demo& demo) {
    log::info("fat-demo: 8. errors on %s (VALKFULL): broken chains, a full volume",
              demo.m_p2_name.view());
    const StringView full = demo.m_p2_boot.view();
    char* const buffer = demo.m_a;
    size_t size = 0;
    fat32::ChainInfo info;
    const Path loop = join(full, "LOOP.BIN");
    expect(demo, get_file(loop.view(), Span<char>{buffer, kBufferBytes}, 4096, size),
           sys::Status::kCorrupt, "read LOOP.BIN (its chain loops)");
    check(demo,
          chain(loop.view(), info) == fs::Status::kCorrupt && info.m_fault == fat32::Link::kNext,
          "LOOP.BIN: the walk stops after %u clusters, the size's worth, at cluster %u",
          info.m_clusters, info.m_last_cluster);
    expect(demo, sys::remove(loop.view()), sys::Status::kCorrupt, "rm LOOP.BIN (not freed)");
    sys::FileStat stat;
    expect(demo, sys::stat(loop.view(), stat), sys::Status::kOk, "LOOP.BIN is still there");
    const Path badlink = join(full, "BADLINK.BIN");
    expect(demo, get_file(badlink.view(), Span<char>{buffer, kBufferBytes}, 4096, size),
           sys::Status::kCorrupt, "read BADLINK.BIN");
    const fs::Status badlink_chain = chain(badlink.view(), info);
    check(demo, badlink_chain == fs::Status::kCorrupt && info.m_fault == fat32::Link::kReserved,
          "BADLINK.BIN: %s", fat32::link_name(info.m_fault));
    const Path badclus = join(full, "BADCLUS.BIN");
    expect(demo, get_file(badclus.view(), Span<char>{buffer, kBufferBytes}, 4096, size),
           sys::Status::kCorrupt, "read BADCLUS.BIN");
    const fs::Status badclus_chain = chain(badclus.view(), info);
    check(demo, badclus_chain == fs::Status::kCorrupt && info.m_fault == fat32::Link::kBad,
          "BADCLUS.BIN: %s", fat32::link_name(info.m_fault));
    check(demo,
          get_file(join(full, "README.TXT").view(), Span<char>{buffer, kBufferBytes}, 4096,
                   size) == sys::Status::kOk &&
                    StringView{buffer, size}.substr(0, 32) == "VALKFULL: nearly full on purpose",
          "README.TXT on the same volume still reads (%u bytes)", size);

    // A full volume: the free clusters, then one more.
    const Path test = join(full, "FULLTEST.BIN");
    static_cast<void>(sys::remove(test.view()));  // left by an interrupted run
    const uint32_t free = free_clusters(full);
    check(demo, free != ~uint32_t{0} && free <= 128, "%u clusters free on %s", free, full);
    if (free == ~uint32_t{0} || free > 128) {
        return;
    }
    lib::fill_bytes(reinterpret_cast<unsigned char*>(demo.m_b), 'Z', kBufferBytes);
    const size_t too_much = (size_t{free} + 1) * 512;
    expect(demo, put_file(test.view(), StringView{demo.m_b, too_much}, too_much),
           sys::Status::kNoSpace,
           "write %u bytes (one cluster more than free)", too_much);
    check(demo, size_of(test.view()) == 0 && free_clusters(full) == free,
          "nothing of it was stored: size %u, %u clusters free", size_of(test.view()),
          free_clusters(full));
    const size_t exact = size_t{free} * 512;
    expect(demo, put_file(test.view(), StringView{demo.m_b, exact}, 4096), sys::Status::kOk,
           "write %u bytes (exactly the free space)", exact);
    check(demo, free_clusters(full) == 0 && size_of(test.view()) == exact, "the volume is full");
    expect(demo, put_file(test.view(), "x", 1, true), sys::Status::kNoSpace, "append 1 byte");
    expect(demo, sys::make_directory(join(full, "NEWDIR").view()), sys::Status::kNoSpace,
           "mkdir (needs a cluster)");
    expect(demo, sys::create_file(join(full, "EMPTY2.TXT").view()), sys::Status::kOk,
           "create an empty file (needs no cluster)");
    expect(demo, sys::remove(join(full, "EMPTY2.TXT").view()), sys::Status::kOk, "rm it");
    expect(demo, sys::remove(test.view()), sys::Status::kOk, "rm FULLTEST.BIN");
    check(demo, free_clusters(full) == free, "%u clusters free again", free_clusters(full));
    uint8_t fsinfo[8] = {};
    fat32::VolumeInfo volume_info;
    const bool fsinfo_read =
        volume(full, volume_info) &&
        io::read_bytes(demo.m_p2,
                       (uint64_t{volume_info.m_boot.m_fsinfo_sector} << 9) + fat32::kOffFsInfoFree,
                       Span<uint8_t>{fsinfo})
            .ok();
    const uint32_t fsinfo_free = fat32::load32(Span<const uint8_t>{fsinfo}, 0);
    check(demo, fsinfo_read && fsinfo_free == free, "FSInfo on the disk says %u free", fsinfo_free);

    // Read-only.
    expect(demo, sys::unmount(full), sys::Status::kOk, "umount %s", full);
    expect(demo, sys::mount(demo.m_p2_name.view(), kReadOnly, sys::kMountReadOnly),
           sys::Status::kOk, "mount -r %s %s", demo.m_p2_name.view(), kReadOnly);
    expect(demo, sys::create_file(join(kReadOnly, "NEW.TXT").view()), sys::Status::kReadOnly,
           "create on the read-only mount");
    expect(demo, put_file(join(kReadOnly, "README.TXT").view(), "x", 1, true),
           sys::Status::kReadOnly, "append on the read-only mount");
    expect(demo, sys::remove(join(kReadOnly, "README.TXT").view()), sys::Status::kReadOnly,
           "rm on the read-only mount");
    check(demo, size_of(join(kReadOnly, "README.TXT").view()) > 32,
          "reading still works on the read-only mount");
    expect(demo, sys::unmount(kReadOnly), sys::Status::kOk, "umount %s", kReadOnly);
    expect(demo, sys::mount(demo.m_p2_name.view(), full, 0), sys::Status::kOk, "mount %s %s",
           demo.m_p2_name.view(), full);
}

// ---- 9. Sectors no file system operation may touch -------------------------------------

void part_boundaries(Demo& demo) {
    log::info("fat-demo: 9. the sectors around and between the volumes, and the FAT copies");
    struct Marker {
        uint64_t m_sector;
        StringView m_text;
    };
    const Marker markers[] = {
        {0, kDiskSignature},
        {1, "VALKRYIE-FAT-DISK GAP: sector 1"},
        {2047, "VALKRYIE-FAT-DISK GAP: sector 2047"},
        {kP3Start, "VALKRYIE-FAT-DISK p3 FIRST"},
        {kTailSector - 1, "VALKRYIE-FAT-DISK p3 LAST"},
        {kTailSector, "VALKRYIE-FAT-DISK TAIL"},
        {kDiskSectors - 1, "VALKRYIE-FAT-DISK-END"},
    };
    for (const Marker& marker : markers) {
        uint8_t head[48] = {};
        check(demo,
              io::read_bytes(demo.m_disk, marker.m_sector * kSector, Span<uint8_t>{head}).ok() &&
                        starts_with(Span<const uint8_t>{head}, marker.m_text),
              "sector %u of %s still holds \"%s\"", marker.m_sector, demo.m_disk_name.view(),
              marker.m_text);
    }
    uint8_t mbr[2] = {};
    check(demo, io::read_bytes(demo.m_disk, 510, Span<uint8_t>{mbr}).ok() && mbr[0] == 0x55 &&
                    mbr[1] == 0xAA,
          "the MBR's boot signature 55 AA");
    // The two FATs of each volume are the same (mirroring).
    const DeviceId volumes[] = {demo.m_p1, demo.m_p2};
    for (const DeviceId id : volumes) {
        fat32::Probe probe;
        if (fat32::probe(id, probe) != fs::Status::kOk) {
            check(demo, false, "probe device %u", id);
            continue;
        }
        const fat32::BootSector& boot = probe.m_boot;
        const uint32_t per_call = kBufferBytes / kSector;
        bool same = true;
        for (uint32_t sector = 0; sector < boot.m_fat_sectors && same; sector += per_call) {
            const uint32_t count =
                boot.m_fat_sectors - sector < per_call ? boot.m_fat_sectors - sector : per_call;
            const size_t bytes = size_t{count} * kSector;
            same = io::read_sectors(id, boot.m_reserved_sectors + sector, count,
                                    Span<uint8_t>{reinterpret_cast<uint8_t*>(demo.m_a), bytes})
                       .ok() &&
                   io::read_sectors(id, boot.m_reserved_sectors + boot.m_fat_sectors + sector,
                                    count,
                                    Span<uint8_t>{reinterpret_cast<uint8_t*>(demo.m_b), bytes})
                       .ok() &&
                   memcmp(demo.m_a, demo.m_b, bytes) == 0;
        }
        check(demo, same, "label \"%s\": FAT 1 and FAT 2 identical (%u sectors each)",
              boot.label(), boot.m_fat_sectors);
    }
}

// ---- 10. The record for the next boot --------------------------------------------------

void part_record(Demo& demo) {
    log::info("fat-demo: 10. this run's files, for the next boot (and for mtools)");
    const Path dir = join(kFat, "demo");
    static_cast<void>(sys::make_directory(dir.view()));
    const size_t bytes = run_lines(demo.m_b, demo.m_run, kPatternLines);
    expect(demo,
           put_file(join(dir.view(), "PATTERN.TXT").view(), StringView{demo.m_b, bytes}, 4096),
           sys::Status::kOk, "write demo/PATTERN.TXT (run %u, %u bytes)", demo.m_run, bytes);
    lib::FixedString<40> record;
    record.format("VALKRYIE fat-demo run %u\n", demo.m_run);
    expect(demo, put_file(join(dir.view(), "RUN.TXT").view(), record.view(), 64), sys::Status::kOk,
           "write demo/RUN.TXT");
    expect(demo, put_file(join(dir.view(), "Written by VALKRYIE.txt").view(),
                          "A long name written by the kernel, for mtools to read.\n", 64),
           sys::Status::kOk, "write \"demo/Written by VALKRYIE.txt\"");
    expect(demo, sys::make_directory(join(dir.view(), "Sub Directory").view()), sys::Status::kOk,
           "mkdir \"demo/Sub Directory\"");
    expect(demo, put_file(join(dir.view(), "Sub Directory/inner.txt").view(), "inner\n", 64),
           sys::Status::kOk, "write \"demo/Sub Directory/inner.txt\"");
    // Back where the boot had it, for the shell.
    expect(demo, sys::unmount(kFat), sys::Status::kOk, "umount %s", kFat);
    expect(demo, sys::mount(demo.m_p1_name.view(), demo.m_p1_boot.view(), 0), sys::Status::kOk,
           "mount %s %s (as at boot)", demo.m_p1_name.view(), demo.m_p1_boot.view());
    const Path again = join(demo.m_p1_boot.view(), "demo/RUN.TXT");
    check(demo, file_is(again.view(), record.view(), demo.m_a, 64),
          "after a fresh mount: %s is \"VALKRYIE fat-demo run %u\"", again.view(), demo.m_run);
}

void run_demo(void* /*arg*/) {
    log::info("fat-demo: FAT32 file system demonstration (process %u)", proc::current_pid());
    Demo demo;
    demo.m_a = static_cast<char*>(heap::kmalloc(kBufferBytes, 64));
    demo.m_b = static_cast<char*>(heap::kmalloc(kBufferBytes, 64));
    if (demo.m_a == nullptr || demo.m_b == nullptr) {
        check(demo, false, "memory for the demonstration's buffers");
    } else {
        part_detection(demo);
        if (demo.m_disk != kNoDevice) {
            part_geometry(demo);
            part_mounts(demo);
            part_host_files(demo);
            part_previous_run(demo);
            part_files(demo);
            part_threads(demo);
            part_errors(demo);
            part_boundaries(demo);
            part_record(demo);
        }
    }
    heap::kfree(demo.m_b);
    heap::kfree(demo.m_a);
    if (demo.m_passed == demo.m_cases) {
        log::info("fat-demo: all %u checks passed", demo.m_cases);
    } else {
        log::warn("fat-demo: %u of %u checks passed", demo.m_passed, demo.m_cases);
    }
}

}  // namespace

void start_fat32_demo() {
    proc::ProcessId pid = 0;
    sched::ThreadId thread = 0;
    if (const proc::Status status = proc::spawn("fat-demo", &run_demo, nullptr, pid, thread);
        status != proc::Status::kOk) {
        log::warn("fat-demo: not started: %s", proc::status_name(status));
        return;
    }
    log::info("fat-demo: process %u started (\"fatdemo\" on the command line)", pid);
}

}  // namespace valk::storage
