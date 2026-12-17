#pragma once

// The open files of every process (ROADMAP 9.6, ARCHITECTURE.md §8): one table
// per process, from handle to file. Private to kernel/services/: the kernel's
// own services reach it through sys::open() and the rest of sys/fs.hpp, ring-3
// programs through the system calls, which call the same functions.
//
// - A table belongs to the process whose thread opens the first file, and goes
//   back when that process has ended: close_all() is the process manager's end
//   hook. There are as many tables as processes, so one is always free.
// - Each open() gives a handle of its own, with its own position: two handles
//   on one file, in one process or in two, do not move each other. The file's
//   data and size are shared, through its node.
// - A handle keeps its file in place: the services refuse to remove a file that
//   is open (is_open()) or to unmount its file system (is_in_use()), in
//   whichever process. Nodes of a disk file system live until it is unmounted,
//   so a handle's node pointer is always valid.
// - Closing does no I/O: writes reach the disk before write() returns. That is
//   what lets a process's end close its files from the reaper.
//
// The callers hold the VFS lock, except close_all(), which touches only the
// table of a process that has no thread left. It may empty that table while a
// preempted thread is inside one of the others.

#include <stddef.h>
#include <stdint.h>

#include "fs/filesystem.hpp"
#include "fs/node.hpp"
#include "process/process.hpp"
#include "sys/fs.hpp"

namespace valk::services::open_files {

// Handles 0-2 stay free for standard input, output and error.
inline constexpr sys::Handle kFirstHandle = 3;
// Open files per process.
inline constexpr size_t kMaxPerProcess = 16;

struct OpenFile {
    fs::Node* m_node = nullptr;  // nullptr: the handle is not open
    uint64_t m_offset = 0;
    uint32_t m_flags = 0;  // sys::kOpen...
};

// The calling process's open file `handle`, or nullptr.
[[nodiscard]] OpenFile* find(sys::Handle handle);

// The calling process's lowest handle that is not open, and its entry, for the
// caller to fill; nullptr if all are open.
[[nodiscard]] OpenFile* free_slot(sys::Handle& handle);

// Whether any process has `node` open.
[[nodiscard]] bool is_open(const fs::Node& node);

// Whether any process has a file or directory of `fs` open.
[[nodiscard]] bool is_in_use(const fs::FileSystem& fs);

// Closes every file of process `pid`, which has ended (proc::EndHook).
void close_all(proc::ProcessId pid);

}  // namespace valk::services::open_files
