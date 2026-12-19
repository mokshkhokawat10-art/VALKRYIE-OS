// fstest (ROADMAP 9.8): the directory calls from ring 3, step by step, in the
// current directory or in the one it is given (a writable file system, such as
// /mnt/ata0p1). It makes the directory fstest.tmp there, goes into it with
// change_directory(), writes two files through relative paths, lists the
// directory, renames one file, removes both, goes back and removes the
// directory: what it leaves is what it found. Each step prints one line; the
// first that fails ends it with exit code 1.
//
//     fstest [directory]

#include "user/ulib.hpp"

using namespace valk;

namespace {

constexpr const char* kDirectory = "fstest.tmp";

void fail(const char* step, ulib::Error error) {
    ulib::println("fstest: %s: %s", step, ulib::error_name(error));
    ulib::exit(1);
}

template <typename T>
void check(const ulib::Result<T>& result, const char* step) {
    if (!result.ok()) {
        fail(step, result.error());
    }
}

void show_cwd(const char* when) {
    char buffer[syscall::kMaxPathLength + 1];
    const ulib::Result<size_t> size = ulib::current_directory(buffer);
    check(size, "current_directory");
    ulib::println("fstest: %s: current directory %s", when,
                  lib::StringView{buffer, size.value()});
}

void write_file(const char* path, lib::StringView text) {
    const ulib::Result<ulib::FileDescriptor> file =
        ulib::open(path, ulib::kOpenWrite | ulib::kOpenCreate | ulib::kOpenTruncate);
    check(file, "open for writing");
    const ulib::Result<size_t> written = ulib::write(file.value(), text);
    check(written, "write");
    check(ulib::close(file.value()), "close");
    ulib::println("fstest: wrote %u bytes to %s", written.value(), path);
}

void list(const char* path) {
    const ulib::Result<ulib::FileDescriptor> directory = ulib::open(path, ulib::kOpenRead);
    check(directory, "open the directory");
    ulib::println("fstest: the entries of %s:", path);
    for (uint64_t index = 0;; ++index) {
        ulib::DirEntry entry;
        const ulib::Result<bool> more = ulib::read_directory(directory.value(), index, entry);
        check(more, "read_directory");
        if (!more.value()) {
            break;
        }
        ulib::println("fstest:   %s %-12s %u %s", entry.m_directory ? "dir " : "file",
                      entry.name(), entry.m_size, entry.m_directory ? "entries" : "bytes");
    }
    check(ulib::close(directory.value()), "close the directory");
}

void expect_error(const ulib::Result<ulib::Done>& result, ulib::Error error, const char* step) {
    if (result.ok() || result.error() != error) {
        ulib::println("fstest: %s: expected '%s'", step, ulib::error_name(error));
        ulib::exit(1);
    }
    ulib::println("fstest: %s refused as expected: %s", step, ulib::error_name(error));
}

}  // namespace

int main() {
    if (ulib::argc() > 2) {
        ulib::println("usage: fstest [directory]");
        return 2;
    }
    if (ulib::argc() == 2) {
        check(ulib::change_directory(ulib::arg(1)), "change_directory to the argument");
    }
    show_cwd("start");

    check(ulib::make_directory(kDirectory), "make_directory");
    ulib::println("fstest: made directory %s", kDirectory);
    expect_error(ulib::make_directory(kDirectory), ulib::Error::kExists, "make it again");

    check(ulib::change_directory(kDirectory), "change_directory");
    show_cwd("inside");

    write_file("first.txt", "a file written from ring 3\n");
    write_file("second.txt", "another one\nwith two lines\n");
    list(".");

    check(ulib::rename("first.txt", "renamed.txt"), "rename");
    ulib::println("fstest: renamed first.txt to renamed.txt");
    const ulib::Result<ulib::FileInfo> info = ulib::stat("renamed.txt");
    check(info, "stat the renamed file");
    ulib::println("fstest: renamed.txt has %u bytes", info.value().m_size);
    list(".");

    check(ulib::change_directory(".."), "change_directory ..");
    show_cwd("back");
    expect_error(ulib::remove(kDirectory), ulib::Error::kNotEmpty, "remove a full directory");

    check(ulib::remove("fstest.tmp/renamed.txt"), "remove renamed.txt");
    check(ulib::remove("fstest.tmp/second.txt"), "remove second.txt");
    check(ulib::remove(kDirectory), "remove the directory");
    ulib::println("fstest: removed the files and %s", kDirectory);
    expect_error(ulib::change_directory(kDirectory), ulib::Error::kNotFound,
                 "change_directory to it");
    ulib::println("fstest: all steps passed");
    return 0;
}
