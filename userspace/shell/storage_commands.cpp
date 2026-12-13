// The shell's block device commands (ROADMAP 9.2): lsblk lists the registered
// block devices, readsec shows the start of one sector. Read-only, through
// the system service API (sys/storage.hpp).

#include <stddef.h>
#include <stdint.h>

#include "commands.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "sys/console.hpp"
#include "sys/storage.hpp"
#include "sys/types.hpp"

namespace valk::shell {

namespace {

// readsec shows at most this much of a sector: 16 rows of 16 bytes.
constexpr size_t kMaxShownBytes = 256;
constexpr size_t kDefaultShownBytes = 128;
constexpr size_t kBytesPerRow = 16;

// A size in the largest unit that keeps it at least 1: "32 MiB".
void print_size(uint64_t bytes) {
    if (bytes >= (uint64_t{1} << 30)) {
        sys::print("%4u GiB", bytes >> 30);
    } else if (bytes >= (uint64_t{1} << 20)) {
        sys::print("%4u MiB", bytes >> 20);
    } else {
        sys::print("%4u KiB", bytes >> 10);
    }
}

char printable(uint8_t byte) {
    return (byte >= 0x20 && byte < 0x7F) ? static_cast<char>(byte) : '.';
}

}  // namespace

void run_lsblk(const Arguments& /*args*/) {
    const size_t count = sys::block_device_count();
    if (count == 0) {
        sys::print("No block devices. Attach a disk to QEMU's primary IDE channel "
                   "(make run-disk).\n");
        return;
    }
    sys::print("NAME     ID  KIND             SECTORS  SECTOR      SIZE  MODE  MODEL\n");
    for (size_t i = 0; i < count; ++i) {
        sys::BlockDeviceInfo info;
        if (const sys::Status status = sys::block_device_info(i, info);
            status != sys::Status::kOk) {
            report("lsblk", "device", status);
            return;
        }
        sys::print("%-7s %3u  %-14s %9u  %6u  ", lib::StringView{info.m_name}, info.m_id,
                   lib::StringView{info.m_kind}, info.m_sector_count, info.m_sector_size);
        print_size(info.m_sector_count * info.m_sector_size);
        sys::print("  %s  %s\n", lib::StringView{info.m_read_only ? "ro" : "rw"},
                   lib::StringView{info.m_model});
    }
}

void run_readsec(const Arguments& args) {
    uint64_t lba = 0;
    uint64_t shown = kDefaultShownBytes;
    if (args.size() < 3 || args.size() > 4 || !parse_unsigned(args[2], lba) ||
        (args.size() == 4 && !parse_unsigned(args[3], shown))) {
        report("readsec", "usage: readsec <device> <sector> [bytes]");
        return;
    }
    if (shown == 0 || shown > kMaxShownBytes) {
        report("readsec", "bytes: 1 to 256");
        return;
    }
    uint8_t bytes[kMaxShownBytes] = {};
    uint32_t sector_size = 0;
    const lib::Span<uint8_t> out{bytes, static_cast<size_t>(shown)};
    if (const sys::Status status = sys::read_block(args[1], lba, out, sector_size);
        status != sys::Status::kOk) {
        report("readsec", args[1], status);
        return;
    }
    sys::print("%s sector %u (%u bytes), the first %u:\n", args[1], lba, sector_size, shown);
    for (size_t row = 0; row < out.size(); row += kBytesPerRow) {
        sys::print("%04X  ", row);
        char text[kBytesPerRow + 1] = {};
        for (size_t i = 0; i < kBytesPerRow; ++i) {
            if (row + i < out.size()) {
                sys::print("%02X ", bytes[row + i]);
                text[i] = printable(bytes[row + i]);
            } else {
                sys::print("   ");
                text[i] = ' ';
            }
        }
        sys::print(" %s\n", lib::StringView{text, kBytesPerRow});
    }
}

}  // namespace valk::shell
