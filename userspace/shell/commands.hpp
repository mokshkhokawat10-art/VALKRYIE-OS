#pragma once

// The shell's built-in commands (ROADMAP 5.3, 5.5, 5.7), private to the shell.
// Each takes the tokenized line, its own name first. They use the system
// service API only (include/sys/).

#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "sys/process.hpp"
#include "sys/types.hpp"
#include "tokenizer.hpp"

namespace valk::shell {

using CommandFunction = void (*)(const Arguments& args);

struct Command {
    lib::StringView m_name;
    lib::StringView m_usage;    // the arguments, as help shows them
    lib::StringView m_summary;
    CommandFunction m_run;
};

// system_commands.cpp
void run_clear(const Arguments& args);
void run_echo(const Arguments& args);
void run_version(const Arguments& args);
void run_meminfo(const Arguments& args);
void run_uptime(const Arguments& args);
void run_date(const Arguments& args);
void run_cpuinfo(const Arguments& args);
void run_ps(const Arguments& args);
void run_sleep(const Arguments& args);
void run_reboot(const Arguments& args);
void run_shutdown(const Arguments& args);

// program_commands.cpp
void run_programs(const Arguments& args);
void run_run(const Arguments& args);
void run_kill(const Arguments& args);  // ROADMAP 9.7
// A line whose first word is no command (ROADMAP 9.7): runs the program of that
// name in /bin, or at that path, in the foreground and shows how it ended.
void run_external(const Arguments& args);
// Says which programs started with run -b have ended since the last time.
void report_ended_programs();
// Starts the program items[0] names (a path, or a name in /bin) with the rest as
// its arguments, in the foreground or not, without waiting (ROADMAP 9.8). It gets
// the shell's current directory and standard streams.
[[nodiscard]] sys::Status spawn_program(lib::Span<const lib::StringView> items, bool foreground,
                                        sys::ProcessId& pid);
// "<name>: how it ended", on a row of its own; "[pid] " first for a background one.
void show_exit(const sys::ProcessExit& exit, bool background);

// pipeline.cpp (ROADMAP 9.8): a line with `|`, `<`, `>` or `>>`.
void run_pipeline(const Arguments& args);

// shell.cpp: the built-in command called `name`, or nullptr.
[[nodiscard]] const Command* find_command(lib::StringView name);

// file_commands.cpp
void run_ls(const Arguments& args);
void run_cat(const Arguments& args);
void run_pwd(const Arguments& args);
void run_cd(const Arguments& args);
void run_mkdir(const Arguments& args);
void run_touch(const Arguments& args);
void run_write(const Arguments& args);     // ROADMAP 9.4
void run_rm(const Arguments& args);        // ROADMAP 9.4
void run_truncate(const Arguments& args);  // ROADMAP 9.4
void run_mv(const Arguments& args);        // ROADMAP 9.5
void run_stat(const Arguments& args);      // ROADMAP 9.5
void run_rmdir(const Arguments& args);     // ROADMAP 9.5
void run_attrib(const Arguments& args);    // ROADMAP 9.5

// mount_commands.cpp (ROADMAP 9.4)
void run_mount(const Arguments& args);
void run_umount(const Arguments& args);
void run_df(const Arguments& args);
void run_sync(const Arguments& args);  // ROADMAP 9.5

// storage_commands.cpp (ROADMAP 9.2, 9.3)
void run_lsblk(const Arguments& args);
void run_readsec(const Arguments& args);
void run_disks(const Arguments& args);
void run_diskinfo(const Arguments& args);
void run_partitions(const Arguments& args);
void run_readsector(const Arguments& args);

// hardware_commands.cpp (ROADMAP 10.8)
void run_devices(const Arguments& args);
void run_devinfo(const Arguments& args);
void run_devctl(const Arguments& args);
void run_lspci(const Arguments& args);
void run_acpi(const Arguments& args);
void run_interrupts(const Arguments& args);
void run_drivers(const Arguments& args);

// network_commands.cpp (ROADMAP 12.11)
void run_ifconfig(const Arguments& args);
void run_arp(const Arguments& args);
void run_netstat(const Arguments& args);
void run_netdiag(const Arguments& args);

// shell.cpp: an error line in red, "<command>: <message>" or
// "<command>: <subject>: <status>". Always on the console, also while the
// command's output goes to a file or a pipe (ROADMAP 9.8).
void report(lib::StringView command, lib::StringView message);
void report(lib::StringView command, lib::StringView subject, sys::Status status);

// A decimal number. False if `text` is empty, has another character, or
// overflows.
[[nodiscard]] bool parse_unsigned(lib::StringView text, uint64_t& out);

}  // namespace valk::shell
