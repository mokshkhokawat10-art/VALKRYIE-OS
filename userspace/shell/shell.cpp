// The command shell (ROADMAP 5.2, 5.3; ARCHITECTURE.md §9): prompt, read a
// line, tokenize it, look the command up in the table, run it; a name that is not
// in the table is a program's (ROADMAP 9.7). Uses the system service API only.

#include "shell/shell.hpp"

#include <stddef.h>
#include <stdint.h>

#include "commands.hpp"
#include "lib/parse.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "sys/sys.hpp"
#include "tokenizer.hpp"

namespace valk::shell {

namespace {

void run_help(const Arguments& args);

// Sorted by name, as help lists them.
constexpr Command kCommands[] = {
    {"acpi", "", "show the ACPI tables and power management", &run_acpi},
    {"arp", "", "show the ARP cache: IPv4 to Ethernet addresses", &run_arp},
    {"attrib", "[+r|-r|+h|-h|+s|-s|+a|-a]... <path>...",
     "show or change FAT attributes (read-only, hidden, system, archive)", &run_attrib},
    {"cat", "<file>...", "show the contents of files", &run_cat},
    {"cd", "[directory]", "change the current directory (default /)", &run_cd},
    {"clear", "", "clear the screen", &run_clear},
    {"cpuinfo", "", "show the processor and its features", &run_cpuinfo},
    {"date", "", "show the date and time from the real-time clock", &run_date},
    {"devctl", "attach|detach <id>", "bind a device to its driver again, or let it go",
     &run_devctl},
    {"devices", "[-l]", "the device tree (-l: a list with classes and states)", &run_devices},
    {"devinfo", "<id>", "show a device: driver, status, interrupt, resources", &run_devinfo},
    {"df", "", "show the size and free space of the mounted file systems", &run_df},
    {"diskinfo", "<device>", "show a disk or partition in detail", &run_diskinfo},
    {"disks", "", "list the disks and their partitions", &run_disks},
    {"drivers", "", "list the drivers and how many devices each has", &run_drivers},
    {"echo", "[text]...", "print the arguments", &run_echo},
    {"halt", "", "same as shutdown", &run_shutdown},
    {"help", "[command]", "list the commands, or explain one", &run_help},
    {"ifconfig", "[interface [dhcp | up | down | address[/prefix] [gateway [dns]]]]",
     "show or configure the network interfaces", &run_ifconfig},
    {"interrupts", "", "show the IRQ lines, the MSI vectors and their counts",
     &run_interrupts},
    {"kill", "<pid>", "end a ring-3 program (ps shows the PIDs)", &run_kill},
    {"ls", "[-l] [path]...", "list directories (-l: attributes, size, time)", &run_ls},
    {"lsblk", "", "list the block devices (disks)", &run_lsblk},
    {"lspci", "[-v]", "list the PCI functions (-v: status, interrupt, BARs)", &run_lspci},
    {"meminfo", "", "show physical memory and kernel heap usage", &run_meminfo},
    {"mkdir", "[-p] <directory>...", "create directories (-p: with their parents)", &run_mkdir},
    {"mount", "[-r] [device] [directory]",
     "list mounts, or mount a FAT32 volume (default /mnt/<device>)", &run_mount},
    {"mv", "<source> <destination>", "rename or move a file or directory", &run_mv},
    {"netdiag", "[host]", "check the network step by step, from the card to a host",
     &run_netdiag},
    {"netstat", "[-s | -d]", "list the sockets (-s: counters, -d: the DNS cache)",
     &run_netstat},
    {"partitions", "", "list the partition tables found on the disks", &run_partitions},
    {"programs", "", "list the programs: desktop applications and /bin", &run_programs},
    {"ps", "", "list the threads and their processes", &run_ps},
    {"pwd", "", "print the current directory", &run_pwd},
    {"readsec", "<device> <sector> [bytes]", "show the start of a disk sector (read-only)",
     &run_readsec},
    {"readsector", "<device> <sector> [bytes] [offset]",
     "show part of a sector, through the storage I/O layer (read-only)", &run_readsector},
    {"reboot", "", "restart the machine", &run_reboot},
    {"rm", "[-r] <path>...", "remove files and empty directories (-r: and their contents)",
     &run_rm},
    {"rmdir", "<directory>...", "remove empty directories", &run_rmdir},
    {"run", "[-b] <program> [argument]...",
     "start a desktop application or an ELF program (-b: in the background)", &run_run},
    {"shutdown", "", "power the machine off", &run_shutdown},
    {"sleep", "<milliseconds>", "wait, letting other threads run", &run_sleep},
    {"stat", "<path>...", "show size, attributes and times", &run_stat},
    {"sync", "[-i]", "write out the file systems (-i: and drop their caches)", &run_sync},
    {"touch", "<file>...", "create empty files", &run_touch},
    {"truncate", "<file> <bytes>", "cut a file to a size", &run_truncate},
    {"umount", "<directory>", "unmount the file system mounted on a directory", &run_umount},
    {"uptime", "", "show the time since boot", &run_uptime},
    {"version", "", "show the kernel version", &run_version},
    {"write", "[-a] <file> [text]...", "write a line of text to a file (-a: append)", &run_write},
};

constexpr lib::StringView kPromptStart = "valkryie:";
constexpr lib::StringView kPromptEnd = "> ";
constexpr size_t kPromptPathLength = 40;  // longer paths show their end only

void run_help(const Arguments& args) {
    if (args.size() > 1) {
        const Command* const command = find_command(args[1]);
        if (command == nullptr) {
            report("help", args[1], sys::Status::kNotFound);
            return;
        }
        sys::print("usage: %s %s\n  %s\n", command->m_name, command->m_usage, command->m_summary);
        return;
    }
    sys::print("Commands:\n");
    for (const Command& command : kCommands) {
        sys::print("  %-10s %s\n", command.m_name, command.m_summary);
    }
    sys::print("Keys: Up/Down history, Left/Right/Home/End move, Backspace/Delete erase,\n"
               "      Ctrl+U clear line, Ctrl+C cancel, Ctrl+L clear screen.\n"
               "Any other name runs that program from /bin; Ctrl+C ends it.\n"
               "Redirection and pipes: cmd > file, cmd >> file, prog < file,\n"
               "      cmd | prog | prog (up to 4 commands; only the first may be built in).\n"
               "'help <command>' shows a command's arguments.\n");
}

// "valkryie:<current directory>> ", the directory's end only if it is long.
[[nodiscard]] lib::StringView make_prompt(char (&out)[64]) {
    char directory[sys::kMaxPath] = {};
    size_t directory_length = 0;
    if (sys::current_directory(directory, directory_length) != sys::Status::kOk) {
        directory[0] = '?';
        directory_length = 1;
    }
    size_t size = 0;
    const auto append = [&](lib::StringView text) {
        for (size_t i = 0; i < text.size() && size < sizeof(out); ++i) {
            out[size++] = text[i];
        }
    };
    append(kPromptStart);
    if (directory_length > kPromptPathLength) {
        append("...");
        append(lib::StringView{directory + directory_length - kPromptPathLength,
                               kPromptPathLength});
    } else {
        append(lib::StringView{directory, directory_length});
    }
    append(kPromptEnd);
    return lib::StringView{out, size};
}

void execute(lib::StringView line) {
    Arguments args;
    switch (tokenize(line, args)) {
    case TokenizeStatus::kOk:
        break;
    case TokenizeStatus::kTooManyArguments:
        report("shell", "too many arguments");
        return;
    case TokenizeStatus::kUnterminatedQuote:
        report("shell", "missing closing quote");
        return;
    }
    if (args.empty()) {
        return;
    }
    if (args.has_operators()) {
        run_pipeline(args);  // ROADMAP 9.8
        return;
    }
    const Command* const command = find_command(args[0]);
    if (command == nullptr) {
        run_external(args);
        return;
    }
    command->m_run(args);
}

}  // namespace

const Command* find_command(lib::StringView name) {
    for (const Command& command : kCommands) {
        if (command.m_name == name) {
            return &command;
        }
    }
    return nullptr;
}

void report(lib::StringView command, lib::StringView message) {
    sys::set_color(sys::Color::kLightRed);
    sys::print_console("%s: %s\n", command, message);
    sys::set_color(sys::Color::kLightGray);
}

void report(lib::StringView command, lib::StringView subject, sys::Status status) {
    sys::set_color(sys::Color::kLightRed);
    sys::print_console("%s: %s: %s\n", command, subject, sys::status_name(status));
    sys::set_color(sys::Color::kLightGray);
}

bool parse_unsigned(lib::StringView text, uint64_t& out) {
    return lib::parse_unsigned(text, out);
}

void main(void* /*arg*/) {
    sys::VersionInfo version;
    static_cast<void>(sys::version(version));
    sys::set_color(sys::Color::kWhite);
    sys::print("%s %s shell.", lib::StringView{version.m_name},
               lib::StringView{version.m_version});
    sys::set_color(sys::Color::kLightGray);
    sys::print(" Type 'help' for the list of commands.\n");

    char line[sys::kMaxLine] = {};
    char prompt[64] = {};
    for (;;) {
        report_ended_programs();
        size_t length = 0;
        const sys::Status status = sys::read_line(make_prompt(prompt), line, length);
        if (status != sys::Status::kOk) {
            report("shell", "cannot read input", status);
            return;
        }
        execute(lib::StringView{line, length});
    }
}

}  // namespace valk::shell
