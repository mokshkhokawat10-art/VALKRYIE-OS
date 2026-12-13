#pragma once

// The system calls as functions (ROADMAP 8.5B, ARCHITECTURE.md §9): one per
// call in syscall/abi.hpp, named after it, with typed arguments and results.
// A call the ABI says cannot fail returns its value; one that can fail returns
// Result<T> (user/result.hpp). get_process_info() is in user/process.hpp; text
// output, built on write(), in user/console.hpp.

#include <stddef.h>
#include <stdint.h>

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

// write(channel, buffer, length): writes `length` bytes from `buffer`, at
// most syscall::kMaxWriteLength, to `channel`, which must be
// syscall::kChannelConsole. The number of bytes written; kInvalidArgument for
// another channel; kBadAddress when the bytes are not all readable memory of
// this program (null, unmapped, the kernel's). Text: write(lib::StringView) in
// user/console.hpp, which has no length limit.
[[nodiscard]] Result<size_t> write(uint64_t channel, const void* buffer, size_t length);

}  // namespace valk::ulib
