#pragma once

// The system calls as functions (ROADMAP 8.5B, ARCHITECTURE.md §9): one per
// call in syscall/abi.hpp, named after it, with typed arguments and results.
// A call the ABI says cannot fail returns its value; one that can fail returns
// Result<T> (user/result.hpp). The calls on processes are in user/process.hpp,
// those that open and read files in user/file.hpp, the keyboard's in
// user/input.hpp; text output, built on write(), in user/console.hpp.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"
#include "user/result.hpp"

namespace valk::ulib {

// A process's ID, as the ABI carries it (syscall::ProcessRecord::m_pid).
using ProcessId = uint32_t;

// exit(code): ends the calling process, its other threads included, with exit
// code `code`. Does not return.
[[noreturn]] void exit(int32_t code);

// getpid(): the calling process's PID.
[[nodiscard]] ProcessId getpid();

// yield(): lets the other ready threads run first, then returns.
void yield();

// uptime(): milliseconds since the kernel's timer started.
[[nodiscard]] uint64_t uptime_ms();

// Where write() writes: syscall::kChannelConsole, or a file that open()
// returned (user/file.hpp, ROADMAP 9.6).
using FileDescriptor = uint64_t;

// write(descriptor, buffer, length): writes `length` bytes from `buffer`, at
// most syscall::kMaxWriteLength. The number of bytes written; kBadAddress when
// the bytes are not all readable memory of this program (null, unmapped, the
// kernel's); kInvalidArgument for 0, the keyboard, and 2, which does not exist.
// Files: kBadDescriptor for one that is not open for writing, kReadOnly,
// kNotPermitted, kNoSpace; then nothing is written.
[[nodiscard]] Result<size_t> write(FileDescriptor descriptor, const void* buffer, size_t length);

// Writes all of `data`, in as many calls as it needs. Its size, or the first
// error: to a file, what was written before it stays.
[[nodiscard]] Result<size_t> write(FileDescriptor descriptor, lib::StringView data);

}  // namespace valk::ulib
