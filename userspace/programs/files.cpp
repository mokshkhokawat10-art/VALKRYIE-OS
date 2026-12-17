// files (ROADMAP 9.6): a ring-3 program and the files of the FAT32 development
// disk (make fat-disk): reads one that mtools wrote, keeps a file of its own
// that grows by a line with each boot, writes and reads back one larger than a
// call moves, and is refused what it must be. The runner
// (kernel/syscall/file_demos.cpp) has made RDONLY.TXT read-only and mounted the
// second volume read-only.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"
#include "syscall/abi.hpp"
#include "user/ulib.hpp"

using namespace valk;

namespace {

constexpr char kReadme[] = "/mnt/ata0p1/README.TXT";
constexpr char kLog[] = "/mnt/ata0p1/RING3.LOG";
constexpr char kBig[] = "/mnt/ata0p1/ring three big.bin";
constexpr char kReadOnlyFile[] = "/mnt/ata0p1/RDONLY.TXT";
constexpr char kReadOnlyVolume[] = "/mnt/ata0p2/README.TXT";

// The start of the kernel's direct map of physical memory.
constexpr uintptr_t kKernelAddress = 0xFFFF800000000000;

constexpr size_t kBigSize = 10'000;
constinit uint8_t g_big[kBigSize] = {};
constinit uint8_t g_back[kBigSize] = {};
constinit char g_long_path[300] = {};
constinit size_t g_refused = 0;

[[nodiscard]] uint8_t pattern(size_t index) {
    return static_cast<uint8_t>(index * 7 + index / 256);
}

[[nodiscard]] ulib::FileDescriptor open_or_abort(const char* path, uint64_t flags) {
    const ulib::Result<ulib::FileDescriptor> file = ulib::open(path, flags);
    if (!file.ok()) {
        ulib::println("files: open(%s): %s (%d)", path, ulib::error_name(file.error()),
                      ulib::error_code(file.error()));
        ulib::abort("a file that must open does not");
    }
    return file.value();
}

void close_or_abort(ulib::FileDescriptor file) {
    ulib::require(ulib::close(file).ok(), "close() of an open file succeeds");
}

// The whole file from the descriptor's position into `buffer`, `step` bytes a call.
size_t read_all(ulib::FileDescriptor file, void* buffer, size_t size, size_t step) {
    size_t done = 0;
    for (;;) {
        const size_t want = size - done < step ? size - done : step;
        const ulib::Result<size_t> count =
            ulib::read(file, static_cast<uint8_t*>(buffer) + done, want);
        ulib::require(count.ok(), "read() succeeds");
        if (count.value() == 0) {
            return done;
        }
        done += count.value();
    }
}

void print_info(const char* path) {
    const ulib::Result<ulib::FileInfo> info = ulib::stat(path);
    ulib::require(info.ok(), "stat() of an existing file succeeds");
    const ulib::FileInfo& file = info.value();
    ulib::print("files: stat %s: %s, %u %s, %s%s, attributes 0x%X", path,
                file.m_directory ? "directory" : "file", file.m_size,
                file.m_directory ? "entries" : "bytes", file.file_system(),
                file.m_read_only ? " (read-only mount)" : "", file.m_attributes);
    ulib::println(", modified %04u-%02u-%02u %02u:%02u", file.m_modified.m_year,
                  file.m_modified.m_month, file.m_modified.m_day, file.m_modified.m_hour,
                  file.m_modified.m_minute);
}

template <typename T>
void refused(const ulib::Result<T>& result, ulib::Error expected, lib::StringView what) {
    if (result.ok() || result.error() != expected) {
        ulib::println("files: %s: %s, expected: %s", what,
                      result.ok() ? lib::StringView{"succeeded"} : ulib::error_name(result.error()),
                      ulib::error_name(expected));
        ulib::abort("a call was not refused as it must be");
    }
    ulib::println("files: refused: %s: %s (%d)", what, ulib::error_name(expected),
                  ulib::error_code(expected));
    ++g_refused;
}

void read_what_mtools_wrote() {
    print_info("/mnt/ata0p1");
    print_info(kReadme);
    const ulib::FileDescriptor file = open_or_abort(kReadme, ulib::kOpenRead);
    char text[256];
    const size_t size = read_all(file, text, sizeof(text), 64);
    ulib::println("files: descriptor %u, %u bytes read, 64 a call; the file says:", file, size);
    static_cast<void>(ulib::write(lib::StringView{text, size}));
    close_or_abort(file);
}

// One line per boot: what earlier boots wrote is still there.
void keep_a_log() {
    char text[1024];
    if (const ulib::Result<ulib::FileDescriptor> old = ulib::open(kLog, ulib::kOpenRead);
        old.ok()) {
        const size_t size = read_all(old.value(), text, sizeof(text), sizeof(text));
        ulib::println("files: %s from earlier boots, %u bytes:", kLog, size);
        static_cast<void>(ulib::write(lib::StringView{text, size}));
        close_or_abort(old.value());
    } else {
        ulib::require(old.error() == ulib::Error::kNotFound, "only a missing file is expected");
        ulib::println("files: %s does not exist yet", kLog);
    }
    constexpr lib::StringView kLine = "a line from ring 3, written by /bin/files\n";
    const ulib::FileDescriptor file =
        open_or_abort(kLog, ulib::kOpenWrite | ulib::kOpenCreate | ulib::kOpenAppend);
    const ulib::Result<size_t> written = ulib::write(file, kLine);
    ulib::require(written.ok() && written.value() == kLine.size(), "the line is written");
    close_or_abort(file);
    print_info(kLog);
}

void write_and_read_back() {
    for (size_t i = 0; i < kBigSize; ++i) {
        g_big[i] = pattern(i);
    }
    const ulib::FileDescriptor file = open_or_abort(
        kBig, ulib::kOpenRead | ulib::kOpenWrite | ulib::kOpenCreate | ulib::kOpenTruncate);
    // One call moves at most kMaxWriteLength bytes and says so.
    const ulib::Result<size_t> first = ulib::write(file, g_big, kBigSize);
    ulib::require(first.ok() && first.value() == syscall::kMaxWriteLength, "a short count");
    const ulib::Result<size_t> rest = ulib::write(
        file, lib::StringView{reinterpret_cast<const char*>(g_big) + first.value(),
                              kBigSize - first.value()});
    ulib::require(rest.ok() && first.value() + rest.value() == kBigSize, "all bytes written");

    // A second descriptor on the same file has its own position.
    const ulib::FileDescriptor other = open_or_abort(kBig, ulib::kOpenRead);
    ulib::require(other != file, "another open() gives another descriptor");
    ulib::require(read_all(file, g_back, kBigSize, 512) == 0, "the writer stands at the end");
    ulib::require(read_all(other, g_back, kBigSize, 700) == kBigSize, "the reader at the start");
    size_t wrong = 0;
    for (size_t i = 0; i < kBigSize; ++i) {
        wrong += g_back[i] != pattern(i) ? 1 : 0;
    }
    ulib::require(wrong == 0, "every byte read back is the one written");
    close_or_abort(file);
    close_or_abort(other);
    const ulib::Result<ulib::FileInfo> info = ulib::stat(kBig);
    ulib::require(info.ok() && info.value().m_size == kBigSize, "stat() gives the size");
    ulib::println("files: %s: %u bytes written (%u by the first call), read back through a "
                  "second descriptor, every byte right",
                  kBig, kBigSize, first.value());

    const ulib::FileDescriptor emptied =
        open_or_abort(kBig, ulib::kOpenWrite | ulib::kOpenTruncate);
    close_or_abort(emptied);
    const ulib::Result<ulib::FileInfo> empty = ulib::stat(kBig);
    ulib::require(empty.ok() && empty.value().m_size == 0, "kOpenTruncate empties the file");
}

void be_refused() {
    using ulib::Error;
    // Paths.
    refused(ulib::open("/mnt/ata0p1/missing.txt", ulib::kOpenRead), Error::kNotFound,
            "open() of a missing file");
    refused(ulib::open("/nowhere/new.txt", ulib::kOpenWrite | ulib::kOpenCreate), Error::kNotFound,
            "creating a file in a missing directory");
    refused(ulib::open("/mnt/ata0p1/README.TXT/x", ulib::kOpenRead), Error::kNotDirectory,
            "a path through a file");
    refused(ulib::open("README.TXT", ulib::kOpenRead), Error::kInvalidArgument, "a relative path");
    refused(ulib::open("", ulib::kOpenRead), Error::kInvalidArgument, "an empty path");
    for (char& c : g_long_path) {
        c = 'x';
    }
    g_long_path[0] = '/';
    g_long_path[sizeof(g_long_path) - 1] = '\0';
    refused(ulib::open(g_long_path, ulib::kOpenRead), Error::kNameTooLong,
            "a path of 299 characters");
    refused(ulib::stat("/mnt/ata0p1/missing.txt"), Error::kNotFound, "stat() of a missing file");
    // Flags and permissions.
    refused(ulib::open(kReadme, 0), Error::kInvalidArgument, "open() without read or write");
    refused(ulib::open(kReadme, ulib::kOpenRead | ulib::kOpenTruncate), Error::kInvalidArgument,
            "truncating without write");
    refused(ulib::open(kReadme, ulib::kOpenRead | (uint64_t{1} << 40)), Error::kInvalidArgument,
            "an unknown flag");
    refused(ulib::open("/mnt/ata0p1/docs", ulib::kOpenWrite), Error::kIsDirectory,
            "writing to a directory");
    refused(ulib::open(kReadOnlyFile, ulib::kOpenWrite), Error::kNotPermitted,
            "writing to a file with the read-only attribute");
    refused(ulib::open(kReadOnlyVolume, ulib::kOpenWrite), Error::kReadOnly,
            "writing on a read-only mount");
    refused(ulib::open("/mnt/ata0p2/new.txt", ulib::kOpenWrite | ulib::kOpenCreate),
            Error::kReadOnly, "creating on a read-only mount");
    print_info(kReadOnlyVolume);
    // Pointers.
    const auto* const kernel = reinterpret_cast<const char*>(kKernelAddress);
    refused(ulib::open(nullptr, ulib::kOpenRead), Error::kBadAddress, "a null path");
    refused(ulib::open(kernel, ulib::kOpenRead), Error::kBadAddress, "a path in kernel memory");
    const ulib::FileDescriptor file = open_or_abort(kReadme, ulib::kOpenRead);
    refused(ulib::read(file, reinterpret_cast<void*>(kKernelAddress), 16), Error::kBadAddress,
            "read() into kernel memory");
    refused(ulib::read(file, const_cast<char*>(kReadme), 4), Error::kBadAddress,
            "read() into read-only memory");
    char start[8] = {};
    const ulib::Result<size_t> count = ulib::read(file, start, sizeof(start));
    ulib::require(count.ok() && lib::StringView{start, sizeof(start)} == "VALKRYIE",
                  "a refused read() leaves the position alone");
    const ulib::FileDescriptor log = open_or_abort(kLog, ulib::kOpenWrite | ulib::kOpenAppend);
    refused(ulib::write(log, kernel, 16), Error::kBadAddress, "write() from kernel memory");
    refused(ulib::to_result(ulib::raw_syscall(syscall::Number::kStat,
                                              reinterpret_cast<uintptr_t>(kReadme), kKernelAddress,
                                              sizeof(syscall::FileRecord))),
            Error::kBadAddress, "stat() into kernel memory");
    refused(ulib::to_result(ulib::raw_syscall(syscall::Number::kStat,
                                              reinterpret_cast<uintptr_t>(kReadme),
                                              reinterpret_cast<uintptr_t>(g_back), 8)),
            Error::kInvalidArgument, "stat() into 8 bytes");
    // Descriptors.
    refused(ulib::write(file, "x", 1), Error::kBadDescriptor, "write() to a file open for reading");
    refused(ulib::read(log, g_back, 1), Error::kBadDescriptor, "read() from one open for writing");
    const ulib::FileDescriptor directory = open_or_abort("/mnt/ata0p1/docs", ulib::kOpenRead);
    refused(ulib::read(directory, g_back, 1), Error::kIsDirectory, "read() from a directory");
    close_or_abort(directory);
    close_or_abort(log);
    close_or_abort(file);
    refused(ulib::read(file, g_back, 1), Error::kBadDescriptor, "read() after close()");
    refused(ulib::close(file), Error::kBadDescriptor, "close() a second time");
    refused(ulib::close(1000), Error::kBadDescriptor, "close(1000)");
    refused(ulib::close((uint64_t{1} << 32) + 3), Error::kBadDescriptor, "close(2^32 + 3)");
    refused(ulib::read(0, g_back, 1), Error::kNotForeground,
            "read() of the keyboard from the background");
    refused(ulib::close(syscall::kChannelConsole), Error::kInvalidArgument,
            "close() of the console");
    // All descriptors open, then one more.
    ulib::FileDescriptor open[syscall::kMaxOpenFiles] = {};
    for (ulib::FileDescriptor& one : open) {
        one = open_or_abort(kReadme, ulib::kOpenRead);
    }
    refused(ulib::open("/mnt/ata0p1/seventeen.txt", ulib::kOpenWrite | ulib::kOpenCreate),
            Error::kTooManyFiles, "a 17th open file");
    for (const ulib::FileDescriptor one : open) {
        close_or_abort(one);
    }
    refused(ulib::stat("/mnt/ata0p1/seventeen.txt"), Error::kNotFound,
            "stat() of it: the refused open() created nothing");
}

}  // namespace

int main() {
    read_what_mtools_wrote();
    keep_a_log();
    write_and_read_back();
    be_refused();
    ulib::println("files: %u calls refused as they must be; done", g_refused);
    return 0;
}
