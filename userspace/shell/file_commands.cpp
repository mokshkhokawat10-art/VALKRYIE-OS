// The shell's file commands (ROADMAP 5.5): listing, reading, navigating and
// creating files and directories through the system service API.

#include <stddef.h>
#include <stdint.h>

#include "commands.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "sys/sys.hpp"

namespace valk::shell {

namespace {

constexpr size_t kReadChunk = 256;

void print_entry(const sys::DirEntry& entry) {
    if (entry.m_type == sys::FileType::kDirectory) {
        sys::print("     <dir>  ");
        sys::set_color(sys::Color::kLightBlue);
        sys::print("%s/\n", lib::StringView{entry.m_name});
        sys::set_color(sys::Color::kLightGray);
    } else {
        sys::print("%10u  %s\n", entry.m_size, lib::StringView{entry.m_name});
    }
}

void list(lib::StringView path, bool with_heading) {
    sys::FileStat info;
    if (const sys::Status status = sys::stat(path, info); status != sys::Status::kOk) {
        report("ls", path, status);
        return;
    }
    if (info.m_type == sys::FileType::kFile) {
        sys::DirEntry entry;
        sys::copy_string(path, entry.m_name);
        entry.m_type = sys::FileType::kFile;
        entry.m_size = info.m_size;
        print_entry(entry);
        return;
    }
    sys::Handle handle = 0;
    if (const sys::Status status = sys::open(path, sys::kOpenRead, handle);
        status != sys::Status::kOk) {
        report("ls", path, status);
        return;
    }
    if (with_heading) {
        sys::print("%s:\n", path);
    }
    sys::DirEntry entry;
    size_t count = 0;
    while (sys::read_dir(handle, count, entry) == sys::Status::kOk) {
        print_entry(entry);
        ++count;
    }
    if (count == 0) {
        sys::print("(empty)\n");
    }
    static_cast<void>(sys::close(handle));
}

void show(lib::StringView path) {
    sys::Handle handle = 0;
    if (const sys::Status status = sys::open(path, sys::kOpenRead, handle);
        status != sys::Status::kOk) {
        report("cat", path, status);
        return;
    }
    char buffer[kReadChunk];
    char last = '\n';
    for (;;) {
        size_t count = 0;
        const sys::Status status = sys::read(handle, buffer, count);
        if (status != sys::Status::kOk) {
            report("cat", path, status);
            break;
        }
        if (count == 0) {
            break;
        }
        sys::write(lib::StringView{buffer, count});
        last = buffer[count - 1];
    }
    if (last != '\n') {
        sys::write("\n");  // the next prompt on its own row
    }
    static_cast<void>(sys::close(handle));
}

}  // namespace

void run_ls(const Arguments& args) {
    if (args.size() < 2) {
        list(".", false);
        return;
    }
    for (size_t i = 1; i < args.size(); ++i) {
        list(args[i], args.size() > 2);
    }
}

void run_cat(const Arguments& args) {
    if (args.size() < 2) {
        report("cat", "usage: cat <file>...");
        return;
    }
    for (size_t i = 1; i < args.size(); ++i) {
        show(args[i]);
    }
}

void run_pwd(const Arguments& /*args*/) {
    char path[sys::kMaxPath] = {};
    size_t length = 0;
    if (const sys::Status status = sys::current_directory(path, length);
        status != sys::Status::kOk) {
        report("pwd", "current directory", status);
        return;
    }
    sys::write(lib::StringView{path, length});
    sys::write("\n");
}

void run_cd(const Arguments& args) {
    if (args.size() > 2) {
        report("cd", "usage: cd [directory]");
        return;
    }
    const lib::StringView target = args.size() == 2 ? args[1] : lib::StringView{"/"};
    if (const sys::Status status = sys::change_directory(target); status != sys::Status::kOk) {
        report("cd", target, status);
    }
}

void run_mkdir(const Arguments& args) {
    if (args.size() < 2) {
        report("mkdir", "usage: mkdir <directory>...");
        return;
    }
    for (size_t i = 1; i < args.size(); ++i) {
        if (const sys::Status status = sys::make_directory(args[i]); status != sys::Status::kOk) {
            report("mkdir", args[i], status);
        }
    }
}

void run_touch(const Arguments& args) {
    if (args.size() < 2) {
        report("touch", "usage: touch <file>...");
        return;
    }
    for (size_t i = 1; i < args.size(); ++i) {
        const sys::Status status = sys::create_file(args[i]);
        if (status != sys::Status::kOk && status != sys::Status::kExists) {
            report("touch", args[i], status);
        }
    }
}

// ROADMAP 9.4: writing, removing and truncating, on any file system.

void run_write(const Arguments& args) {
    size_t first = 1;
    bool append = false;
    if (args.size() > 1 && args[1] == "-a") {
        append = true;
        first = 2;
    }
    if (args.size() <= first) {
        report("write", "usage: write [-a] <file> [text]...");
        return;
    }
    const lib::StringView path = args[first];
    // The text: the other arguments joined by single spaces, as one line.
    char text[sys::kMaxLine + 2] = {};
    size_t length = 0;
    for (size_t i = first + 1; i < args.size(); ++i) {
        if (i > first + 1 && length < sys::kMaxLine) {
            text[length++] = ' ';
        }
        for (const char c : args[i]) {
            if (length < sys::kMaxLine) {
                text[length++] = c;
            }
        }
    }
    if (args.size() > first + 1) {
        text[length++] = '\n';
    }
    const uint32_t flags =
        sys::kOpenWrite | sys::kOpenCreate | (append ? sys::kOpenAppend : sys::kOpenTruncate);
    sys::Handle handle = 0;
    if (const sys::Status status = sys::open(path, flags, handle); status != sys::Status::kOk) {
        report("write", path, status);
        return;
    }
    size_t written = 0;
    const sys::Status status = sys::write(handle, lib::StringView{text, length}, written);
    static_cast<void>(sys::close(handle));
    if (status != sys::Status::kOk) {
        report("write", path, status);
    }
}

void run_rm(const Arguments& args) {
    if (args.size() < 2) {
        report("rm", "usage: rm <path>...");
        return;
    }
    for (size_t i = 1; i < args.size(); ++i) {
        if (const sys::Status status = sys::remove(args[i]); status != sys::Status::kOk) {
            report("rm", args[i], status);
        }
    }
}

void run_truncate(const Arguments& args) {
    uint64_t length = 0;
    if (args.size() != 3 || !parse_unsigned(args[2], length)) {
        report("truncate", "usage: truncate <file> <bytes>");
        return;
    }
    if (const sys::Status status = sys::truncate(args[1], length); status != sys::Status::kOk) {
        report("truncate", args[1], status);
    }
}

}  // namespace valk::shell
