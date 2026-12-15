#pragma once

// The user-space file demonstration (ROADMAP 9.6, ARCHITECTURE.md §9). With
// "filedemo" on the kernel command line and the FAT32 development disk attached
// (make run-fat-disk), kmain starts the "file-demo" process, which runs ring-3
// programs from /bin (userspace/programs/) on the files of that disk:
//   1. /bin/files: reads, writes, persists, and is refused what it must be;
//   2. three /bin/fileshare at once on one shared file; while they run the file
//      cannot be removed, and afterwards it can, although none closed it;
//   3. /bin/filewriter, terminated several times while it writes; its file can be
//      removed each time, and the volume's free space is what it was.
// Everything is in the kernel log.

#include <stdint.h>

namespace valk::syscall {

// How long the programs of one step may run.
inline constexpr uint64_t kFileDemoTimeoutMs = 20'000;

// Starts the "file-demo" process. After user::init(), syscall::init(),
// sched::init() and the mounts.
void start_file_demos();

}  // namespace valk::syscall
