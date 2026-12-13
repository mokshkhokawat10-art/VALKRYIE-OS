#pragma once

// The ELF loader's demonstration (ROADMAP 8.6, ARCHITECTURE.md §9). With
// "elfdemo" on the kernel command line, kmain starts the "elf-demo" process, a
// kernel thread that:
//   1. lists /bin, the executables the initrd brought (userspace/programs/);
//   2. has the loader refuse what it must: missing files, a directory, a text
//      file, and copies of /bin/hello damaged one field at a time (class,
//      byte order, machine, type, program headers, segment addresses in the
//      kernel half, the null page and the stack guard, writable code, sizes,
//      alignment, overlap, size, entry point, dynamic linking, TLS, an
//      executable stack), and checks that no frame or heap block stayed;
//   3. runs /bin/hello, /bin/sysinfo, three /bin/procdemo processes at once and
//      /bin/perms, each a ring-3 process loaded from its ELF file, collects
//      each one's exit and compares it with the expected one;
//   4. checks that every frame the processes took came back.
// Everything is in the kernel log.

#include <stdint.h>

namespace valk::exec {

// How long a program, or the three procdemo processes, may run.
inline constexpr uint64_t kDemoTimeoutMs = 5000;

// Starts the "elf-demo" process. After the VFS holds the initrd, user::init()
// and sched::init().
void start_demos();

}  // namespace valk::exec
