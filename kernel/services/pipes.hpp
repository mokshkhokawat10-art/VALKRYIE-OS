#pragma once

// Pipes (ROADMAP 9.8, ARCHITECTURE.md §8): a bounded byte queue in the kernel
// between a process that writes and one that reads, as the shell's `|` makes
// them. Private to kernel/services/: processes reach a pipe through a
// descriptor or a standard stream (open_files.hpp), never by its number.
//
// - Each end counts its references: descriptors and standard streams of any
//   process that hold it. create() gives the caller one of each; add_ref() and
//   release() follow every copy (a stream inherited by a child, a descriptor
//   closed, a process's end). When both counts are 0, the pipe is free again.
// - write() waits while the pipe is full and a reader is left; with no reader
//   it fails with kBrokenPipe. read() waits while the pipe is empty and a
//   writer is left; with no writer it returns 0 bytes, the end of the data.
// - Neither holds the VFS lock or a termination hold while it waits, so a
//   program blocked on a pipe can be ended (Ctrl+C), and the program at the
//   other end can use files meanwhile.
//
// Interrupts off is the lock (one CPU). Any function may be called with
// interrupts off; read() and write() then still block, as sched::wait() does.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "sys/types.hpp"

namespace valk::services::pipes {

using PipeId = int16_t;
inline constexpr PipeId kNoPipe = -1;

inline constexpr size_t kMaxPipes = 16;
inline constexpr size_t kCapacity = 4096;  // bytes a pipe holds

enum class End : uint8_t {
    kRead,
    kWrite,
};

// A new pipe with one reference on each end; kNoPipe if all are in use.
[[nodiscard]] PipeId create();

// One more reference on `end` of `pipe`, which the caller holds already.
void add_ref(PipeId pipe, End end);

// One reference fewer. Wakes the other end's waiters when the last goes.
void release(PipeId pipe, End end);

// Writes all of `data`, waiting for room as often as needed. `count` is what
// went in; kBrokenPipe once no reader is left (what went in before stays).
[[nodiscard]] sys::Status write(PipeId pipe, lib::StringView data, size_t& count);

// Reads up to buffer.size() bytes: waits for at least one, or for the end (no
// writer left, `count` 0). With `one_line`, stops after the first '\n', and
// waits until one has come, the buffer is full or the writers are gone: what
// a program's read() of its standard input expects (syscall/abi.hpp).
[[nodiscard]] sys::Status read(PipeId pipe, lib::Span<char> buffer, size_t& count,
                               bool one_line);

struct Stats {
    size_t m_in_use = 0;
    uint64_t m_created = 0;
};
[[nodiscard]] Stats stats();

}  // namespace valk::services::pipes
