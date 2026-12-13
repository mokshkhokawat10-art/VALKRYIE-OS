#pragma once

// The system-call ABI (ROADMAP 8.5A, ARCHITECTURE.md §9): what a ring-3
// program and the kernel agree on. Self-contained, with no kernel types, so
// that user programs can share it later (ROADMAP 8.5B).
//
// Two entries reach the same dispatcher with the same registers:
//
//   SYSCALL        the fast entry, where the CPU supports it (CPUID
//                  0x80000001 EDX bit 11); clobbers RCX (return RIP) and R11
//                  (RFLAGS), as the instruction does.
//   INT 0x80       the gate from ROADMAP 8.4; always there; clobbers nothing.
//
//   RAX            the call number (Number) in; the result out
//   RDI RSI RDX    arguments 1-3
//   R10 R8 R9      arguments 4-6 (R10, not RCX: SYSCALL overwrites RCX)
//
// Every other register comes back as it was, RCX and R11 aside after SYSCALL.
// A result of 0 or more is the call's value; a negative one is an Error. An
// argument a call does not use is ignored. 32-bit values are taken from an
// argument's low 32 bits.

#include <stddef.h>
#include <stdint.h>

namespace valk::syscall {

enum class Number : uint64_t {
    // exit(code): ends the calling process with exit code `code` (low 32 bits,
    // signed). Its other threads end too. Does not return.
    kExit = 0,
    // write(channel, buffer, length): writes up to kMaxWriteLength bytes from
    // the caller's memory at `buffer` to `channel`, which must be
    // kChannelConsole. Bytes other than printable ASCII, '\n' and '\t' are
    // shown as '?'. Returns the number of bytes written, which is less than
    // `length` only above kMaxWriteLength.
    kWrite = 1,
    // getpid(): the calling process's PID.
    kGetPid = 2,
    // yield(): lets the other ready threads run first. Returns 0.
    kYield = 3,
    // uptime(): milliseconds since the timer started.
    kUptime = 4,
    // get_process_info(pid, buffer, size): fills the ProcessRecord at `buffer`,
    // `size` bytes at least sizeof(ProcessRecord), for the calling process
    // (`pid` 0 or its own PID) or one of its children. Returns
    // sizeof(ProcessRecord).
    kGetProcessInfo = 5,
};

// The number of calls: Number values are 0 to kCallCount - 1.
inline constexpr uint64_t kCallCount = 6;

[[nodiscard]] constexpr bool is_call(uint64_t number) {
    return number < kCallCount;
}

// Arguments per call, at most.
inline constexpr size_t kMaxArguments = 6;

// Negative results. kErrorNoSuchCall is ROADMAP 8.4's value, kept.
inline constexpr int64_t kErrorNoSuchCall = -1;        // RAX is not a Number
inline constexpr int64_t kErrorInvalidArgument = -2;   // an argument out of range
inline constexpr int64_t kErrorBadAddress = -3;        // a buffer not mapped for this access
inline constexpr int64_t kErrorNotPermitted = -4;      // not the caller's to ask for
inline constexpr int64_t kErrorNotFound = -5;          // no such process

// write(): the only channel so far, the kernel console (the kernel log's
// sinks: serial port and screen). The number leaves room for others.
inline constexpr uint64_t kChannelConsole = 1;

// write(): the most bytes one call writes.
inline constexpr uint64_t kMaxWriteLength = 4096;

// get_process_info(): a process's state.
enum class ProcessState : uint8_t {
    kCreated = 0,     // no thread has run yet
    kReady = 1,       // a thread could run, none does
    kRunning = 2,     // one of its threads is on the CPU
    kBlocked = 3,     // every thread waits
    kTerminated = 4,  // its last thread has ended
    kZombie = 5,      // only its exit status is left
};

// get_process_info(): what a program may learn about a process. Fixed layout,
// little-endian, no padding the kernel leaves undefined: the kernel zeroes the
// record before filling it. No kernel or physical address is in it.
struct ProcessRecord {
    uint32_t m_pid;
    uint32_t m_parent;       // the parent's PID; 0 for the kernel
    uint8_t m_state;         // ProcessState
    uint8_t m_reserved[3];   // 0
    uint32_t m_threads;      // threads not yet freed
    uint32_t m_user_threads; // of those, threads that run in ring 3
    uint32_t m_children;     // processes whose parent it is
    uint64_t m_cpu_time_ms;  // CPU time, at the timer's resolution
    uint64_t m_start_time_ms; // uptime() when it was created
    char m_name[24];         // NUL-terminated
};

static_assert(sizeof(ProcessRecord) == 64, "ProcessRecord is ABI: its size is fixed");
static_assert(offsetof(ProcessRecord, m_state) == 8 && offsetof(ProcessRecord, m_threads) == 12 &&
                  offsetof(ProcessRecord, m_cpu_time_ms) == 24 &&
                  offsetof(ProcessRecord, m_start_time_ms) == 32 &&
                  offsetof(ProcessRecord, m_name) == 40,
              "ProcessRecord is ABI: its layout is fixed");

}  // namespace valk::syscall
