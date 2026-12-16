// The shell's file commands (ROADMAP 5.5, 9.4, 9.5): listing, reading,
// navigating, creating, writing, moving and removing files and directories,
// and their metadata, through the system service API.

#include <stddef.h>
#include <stdint.h>

#include "commands.hpp"
#include "lib/fixed_string.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "sys/sys.hpp"

namespace valk::shell {

namespace {

constexpr size_t kReadChunk = 256;
// rm -r goes at most this deep.
constexpr uint32_t kMaxTreeDepth = 16;

using Path = lib::FixedString<sys::kMaxPath>;

// `name` inside the directory `directory`. False if that is longer than a path
// may be: a FixedString cuts what does not fit, and a path cut short would name
// something else.
[[nodiscard]] bool join(lib::StringView directory, lib::StringView name, Path& out) {
    const bool separator = directory.empty() || directory[directory.size() - 1] != '/';
    if (directory.size() + (separator ? 1 : 0) + name.size() > sys::kMaxPath) {
        return false;
    }
    out.clear();
    out.append(directory);
    if (separator) {
        out.append("/");
    }
    out.append(name);
    return true;
}

// The last component of a path ("a/b/" gives "b").
lib::StringView base_name(lib::StringView path) {
    size_t end = path.size();
    while (end > 1 && path[end - 1] == '/') {
        --end;
    }
    size_t start = end;
    while (start > 0 && path[start - 1] != '/') {
        --start;
    }
    return path.substr(start, end - start);
}

// "d-r-a": directory, then FAT's read-only, hidden, system and archive bits.
lib::FixedString<5> attribute_letters(const sys::FileStat& info) {
    lib::FixedString<5> out;
    out.append(info.m_type == sys::FileType::kDirectory ? "d" : "-");
    out.append((info.m_attributes & sys::kAttrReadOnly) != 0 ? "r" : "-");
    out.append((info.m_attributes & sys::kAttrHidden) != 0 ? "h" : "-");
    out.append((info.m_attributes & sys::kAttrSystem) != 0 ? "s" : "-");
    out.append((info.m_attributes & sys::kAttrArchive) != 0 ? "a" : "-");
    return out;
}

void print_time(const sys::DateTime& time, bool with_time) {
    if (time.m_year == 0) {
        sys::write(with_time ? lib::StringView{"-                  "} : lib::StringView{"-"});
        return;
    }
    if (with_time) {
        sys::print("%04u-%02u-%02u %02u:%02u:%02u", time.m_year, time.m_month, time.m_day,
                   time.m_hour, time.m_minute, time.m_second);
    } else {
        sys::print("%04u-%02u-%02u", time.m_year, time.m_month, time.m_day);
    }
}

void print_name(lib::StringView name, bool directory) {
    if (directory) {
        sys::set_color(sys::Color::kLightBlue);
        sys::print("%s/\n", name);
        sys::set_color(sys::Color::kLightGray);
    } else {
        sys::print("%s\n", name);
    }
}

void print_entry(const sys::DirEntry& entry) {
    if (entry.m_type == sys::FileType::kDirectory) {
        sys::print("     <dir>  ");
    } else {
        sys::print("%10u  ", entry.m_size);
    }
    print_name(lib::StringView{entry.m_name}, entry.m_type == sys::FileType::kDirectory);
}

// ls -l: attributes, size, modification time, name (ROADMAP 9.5).
void print_long(lib::StringView path, lib::StringView name) {
    sys::FileStat info;
    if (const sys::Status status = sys::stat(path, info); status != sys::Status::kOk) {
        report("ls", path, status);
        return;
    }
    const bool directory = info.m_type == sys::FileType::kDirectory;
    sys::print("%s ", attribute_letters(info).view());
    if (directory) {
        sys::print("     <dir> ");
    } else {
        sys::print("%10u ", info.m_size);
    }
    print_time(info.m_modified, true);
    sys::print("  ");
    print_name(name, directory);
}

void list(lib::StringView path, bool with_heading, bool long_format) {
    sys::FileStat info;
    if (const sys::Status status = sys::stat(path, info); status != sys::Status::kOk) {
        report("ls", path, status);
        return;
    }
    if (info.m_type == sys::FileType::kFile) {
        if (long_format) {
            print_long(path, path);
            return;
        }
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
    sys::Status listed = sys::read_dir(handle, count, entry);
    while (listed == sys::Status::kOk) {
        if (long_format) {
            const lib::StringView name{entry.m_name};
            Path full;
            if (join(path, name, full)) {
                print_long(full.view(), name);
            } else {
                report("ls", name, sys::Status::kNameTooLong);
            }
        } else {
            print_entry(entry);
        }
        ++count;
        listed = sys::read_dir(handle, count, entry);
    }
    if (listed != sys::Status::kNotFound) {
        report("ls", path, listed);  // an error, not the end of the directory
    } else if (count == 0) {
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

// rm -r: what is inside a directory first, then the directory. Stops at the
// first failure, which it reports. A path with a file system mounted on it or
// below it is refused before anything in it is removed (ROADMAP 9.6).
bool remove_tree(lib::StringView path, uint32_t depth) {
    sys::FileStat info;
    if (const sys::Status status = sys::stat(path, info); status != sys::Status::kOk) {
        report("rm", path, status);
        return false;
    }
    if (info.m_holds_mount) {
        report("rm", path, sys::Status::kBusy);
        return false;
    }
    if (info.m_type == sys::FileType::kDirectory) {
        if (depth == 0) {
            report("rm", "directory tree too deep; nothing more removed");
            return false;
        }
        for (;;) {
            sys::Handle handle = 0;
            if (const sys::Status status = sys::open(path, sys::kOpenRead, handle);
                status != sys::Status::kOk) {
                report("rm", path, status);
                return false;
            }
            sys::DirEntry entry;
            const sys::Status listed = sys::read_dir(handle, 0, entry);
            static_cast<void>(sys::close(handle));
            if (listed == sys::Status::kNotFound) {
                break;  // empty now
            }
            if (listed != sys::Status::kOk) {
                report("rm", path, listed);
                return false;
            }
            const lib::StringView name{entry.m_name};
            Path inside;
            if (!join(path, name, inside)) {
                report("rm", name, sys::Status::kNameTooLong);
                return false;
            }
            if (!remove_tree(inside.view(), depth - 1)) {
                return false;
            }
        }
    }
    if (const sys::Status status = sys::remove(path); status != sys::Status::kOk) {
        report("rm", path, status);
        return false;
    }
    return true;
}

// mkdir -p: every missing directory of the path, the existing ones kept.
void make_parents(lib::StringView path) {
    for (size_t end = 1; end <= path.size(); ++end) {
        if (end != path.size() && path[end] != '/') {
            continue;
        }
        const lib::StringView prefix = path.substr(0, end);
        if (prefix[prefix.size() - 1] == '/') {
            continue;  // "//" or the root
        }
        const sys::Status status = sys::make_directory(prefix);
        if (status != sys::Status::kOk && status != sys::Status::kExists) {
            report("mkdir", prefix, status);
            return;
        }
    }
}

// Whether `option` comes first: shifts the arguments past it.
bool take_option(const Arguments& args, lib::StringView option, size_t& first) {
    if (args.size() > first && args[first] == option) {
        ++first;
        return true;
    }
    return false;
}

}  // namespace

void run_ls(const Arguments& args) {
    size_t first = 1;
    const bool long_format = take_option(args, "-l", first);
    if (args.size() <= first) {
        list(".", false, long_format);
        return;
    }
    for (size_t i = first; i < args.size(); ++i) {
        list(args[i], args.size() > first + 1, long_format);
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
    size_t first = 1;
    const bool parents = take_option(args, "-p", first);
    if (args.size() <= first) {
        report("mkdir", "usage: mkdir [-p] <directory>...");
        return;
    }
    for (size_t i = first; i < args.size(); ++i) {
        if (parents) {
            make_parents(args[i]);
        } else if (const sys::Status status = sys::make_directory(args[i]);
                   status != sys::Status::kOk) {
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
    size_t first = 1;
    const bool recursive = take_option(args, "-r", first);
    if (args.size() <= first) {
        report("rm", "usage: rm [-r] <path>...");
        return;
    }
    for (size_t i = first; i < args.size(); ++i) {
        if (recursive) {
            static_cast<void>(remove_tree(args[i], kMaxTreeDepth));
        } else if (const sys::Status status = sys::remove(args[i]); status != sys::Status::kOk) {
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

// ROADMAP 9.5: moving, metadata, directories, attributes.

void run_mv(const Arguments& args) {
    if (args.size() != 3) {
        report("mv", "usage: mv <source> <destination>");
        return;
    }
    const lib::StringView source = args[1];
    // Into an existing directory under the same name, as in Unix.
    lib::StringView target = args[2];
    Path inside;
    sys::FileStat info;
    if (sys::stat(target, info) == sys::Status::kOk && info.m_type == sys::FileType::kDirectory) {
        if (!join(target, base_name(source), inside)) {
            report("mv", target, sys::Status::kNameTooLong);
            return;
        }
        target = inside.view();
    }
    if (const sys::Status status = sys::rename(source, target); status != sys::Status::kOk) {
        report("mv", source, status);
    }
}

void run_stat(const Arguments& args) {
    if (args.size() < 2) {
        report("stat", "usage: stat <path>...");
        return;
    }
    for (size_t i = 1; i < args.size(); ++i) {
        sys::FileStat info;
        if (const sys::Status status = sys::stat(args[i], info); status != sys::Status::kOk) {
            report("stat", args[i], status);
            continue;
        }
        const bool directory = info.m_type == sys::FileType::kDirectory;
        sys::print("  File: %s\n  Type: %s, ", args[i], directory ? "directory" : "file");
        if (directory) {
            sys::print("%u entries\n", info.m_size);
        } else {
            sys::print("%u bytes\n", info.m_size);
        }
        sys::print("  Attributes: %s  (r read-only, h hidden, s system, a archive)\n",
                   attribute_letters(info).view());
        sys::print("  File system: %s%s, id %u\n", lib::StringView{info.m_fs_type},
                   info.m_read_only ? " (mounted read-only)" : "", info.m_id);
        if (!info.m_has_times) {
            sys::print("  Times: none kept for this entry\n");
            continue;
        }
        sys::print("  Created:  ");
        print_time(info.m_created, true);
        sys::print("\n  Modified: ");
        print_time(info.m_modified, true);
        sys::print("\n  Accessed: ");
        print_time(info.m_accessed, false);
        sys::print("\n");
    }
}

void run_rmdir(const Arguments& args) {
    if (args.size() < 2) {
        report("rmdir", "usage: rmdir <directory>...");
        return;
    }
    for (size_t i = 1; i < args.size(); ++i) {
        sys::FileStat info;
        sys::Status status = sys::stat(args[i], info);
        if (status == sys::Status::kOk && info.m_type != sys::FileType::kDirectory) {
            status = sys::Status::kNotDirectory;
        }
        if (status == sys::Status::kOk) {
            status = sys::remove(args[i]);
        }
        if (status != sys::Status::kOk) {
            report("rmdir", args[i], status);
        }
    }
}

void run_attrib(const Arguments& args) {
    // [+r|-r|+h|-h|+s|-s|+a|-a]... <path>...
    uint32_t set = 0;
    uint32_t clear = 0;
    size_t first = 1;
    for (; first < args.size(); ++first) {
        const lib::StringView word = args[first];
        if (word.size() != 2 || (word[0] != '+' && word[0] != '-')) {
            break;
        }
        uint32_t bit = 0;
        switch (word[1]) {
        case 'r':
            bit = sys::kAttrReadOnly;
            break;
        case 'h':
            bit = sys::kAttrHidden;
            break;
        case 's':
            bit = sys::kAttrSystem;
            break;
        case 'a':
            bit = sys::kAttrArchive;
            break;
        default:
            break;
        }
        if (bit == 0) {
            break;
        }
        (word[0] == '+' ? set : clear) |= bit;
    }
    if (first >= args.size()) {
        report("attrib", "usage: attrib [+r|-r|+h|-h|+s|-s|+a|-a]... <path>...");
        return;
    }
    for (size_t i = first; i < args.size(); ++i) {
        sys::FileStat info;
        if (const sys::Status status = sys::stat(args[i], info); status != sys::Status::kOk) {
            report("attrib", args[i], status);
            continue;
        }
        if (set != 0 || clear != 0) {
            const uint32_t attributes = (info.m_attributes | set) & ~clear;
            if (const sys::Status status = sys::set_attributes(args[i], attributes);
                status != sys::Status::kOk) {
                report("attrib", args[i], status);
                continue;
            }
            static_cast<void>(sys::stat(args[i], info));
        }
        sys::print("%s  %s\n", attribute_letters(info).view(), args[i]);
    }
}

}  // namespace valk::shell
