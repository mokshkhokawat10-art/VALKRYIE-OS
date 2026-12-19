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
// - A handle may stand for one end of a pipe instead of a file (ROADMAP 9.8,
//   pipes.hpp): m_pipe, with kOpenRead or kOpenWrite. Each such entry, handle or
//   stream, holds one reference on its end; clear() and close_all() give it back.
//
// - Each process also has two standard streams (ROADMAP 9.8), the input and the
//   output: empty for the keyboard and the console, or a file or a pipe end its
//   output goes to or its input comes from. A new process inherits its parent's
//   (inherit()), which is how the shell's `>`, `<` and `|` reach a program.
//
// The callers hold the VFS lock for the file entries, except inherit(), which runs
// with interrupts off before the child's first thread exists, and close_all(),
// which touches only the table of a process that has no thread left. It may empty
// that table while a preempted thread is inside one of the others. A pipe entry is
// looked at with interrupts off (take_pipe(), stream_pipe()): a thread that waits
// on a pipe holds no lock.

#include <stddef.h>
#include <stdint.h>

#include "fs/filesystem.hpp"
#include "fs/node.hpp"
#include "pipes.hpp"
#include "process/process.hpp"
#include "sys/fs.hpp"

namespace valk::services::open_files {

// Handles 0-2 stay free for standard input, output and error.
inline constexpr sys::Handle kFirstHandle = 3;
// Open files per process.
inline constexpr size_t kMaxPerProcess = 16;

struct OpenFile {
    fs::Node* m_node = nullptr;  // a file or directory; nullptr: none
    uint64_t m_offset = 0;
    uint32_t m_flags = 0;  // sys::kOpen...; a pipe's: kOpenRead or kOpenWrite
    pipes::PipeId m_pipe = pipes::kNoPipe;  // ROADMAP 9.8: a pipe end instead

    [[nodiscard]] constexpr bool in_use() const {
        return m_node != nullptr || m_pipe != pipes::kNoPipe;
    }
    [[nodiscard]] constexpr bool is_pipe() const { return m_pipe != pipes::kNoPipe; }
    [[nodiscard]] constexpr pipes::End pipe_end() const {
        return (m_flags & sys::kOpenWrite) != 0 ? pipes::End::kWrite : pipes::End::kRead;
    }
};

// The calling process's open file `handle` (a file or a pipe end), or nullptr.
[[nodiscard]] OpenFile* find(sys::Handle handle);

// The calling process's lowest handle that is not open, and its entry, for the
// caller to fill; nullptr if all are open.
[[nodiscard]] OpenFile* free_slot(sys::Handle& handle);

// Empties an entry, giving back its pipe reference.
void clear(OpenFile& file);

// Whether handle `handle` of the calling process is a pipe end; then, with
// interrupts off, one more reference on that end for the caller to release()
// when done, so that it outlives a close() meanwhile. kBadHandle if it is a pipe
// end but not opened for `needed` (kOpenRead or kOpenWrite).
enum class PipeLookup : uint8_t { kNotPipe, kPipe, kBadHandle };
[[nodiscard]] PipeLookup take_pipe(sys::Handle handle, uint32_t needed, pipes::PipeId& pipe);

// The calling process's standard stream: nullptr for the keyboard or the console.
enum class Stream : uint8_t { kInput, kOutput };
[[nodiscard]] OpenFile* stream(Stream which);
// Whether the stream is a pipe end; then one more reference, as take_pipe().
[[nodiscard]] bool stream_pipe(Stream which, pipes::PipeId& pipe);
// Makes `file` that stream (a copy; a pipe end gains a reference); an empty one is
// the keyboard or the console again. What the stream was before is given back.
void set_stream(Stream which, const OpenFile& file);

// The process manager's start hook: the parent's streams for the child.
void inherit(proc::ProcessId parent, proc::ProcessId child);

// Whether any process has `node` open.
[[nodiscard]] bool is_open(const fs::Node& node);

// Whether any process has a file or directory of `fs` open.
[[nodiscard]] bool is_in_use(const fs::FileSystem& fs);

// Closes every file of process `pid`, which has ended (proc::EndHook).
void close_all(proc::ProcessId pid);

}  // namespace valk::services::open_files
