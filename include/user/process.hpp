#pragma once

// Process information for applications (ROADMAP 8.5B, ARCHITECTURE.md §9).
//
// The kernel answers get_process_info() with a syscall::ProcessRecord: its
// wire format, fixed by the ABI, which it copies into the caller's buffer
// after checking that the buffer is the caller's own writable memory. The
// library hands applications a ProcessInfo instead, converted from the record
// field by field: the state as an enum (kUnknown for a value it does not
// know), the name always NUL-terminated and bounded. Neither type is the
// kernel's process control block, and each can grow without breaking the
// other's users.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "syscall/abi.hpp"
#include "user/result.hpp"
#include "user/unistd.hpp"

namespace valk::ulib {

enum class ProcessState : uint8_t {
    kCreated = static_cast<uint8_t>(syscall::ProcessState::kCreated),        // no thread has run yet
    kReady = static_cast<uint8_t>(syscall::ProcessState::kReady),            // could run, does not
    kRunning = static_cast<uint8_t>(syscall::ProcessState::kRunning),        // on the CPU
    kBlocked = static_cast<uint8_t>(syscall::ProcessState::kBlocked),        // every thread waits
    kTerminated = static_cast<uint8_t>(syscall::ProcessState::kTerminated),  // last thread ended
    kZombie = static_cast<uint8_t>(syscall::ProcessState::kZombie),          // only its exit status
    kUnknown = 0xFF,  // a state this library has no name for
};

[[nodiscard]] constexpr ProcessState to_process_state(uint8_t raw) {
    switch (static_cast<syscall::ProcessState>(raw)) {
    case syscall::ProcessState::kCreated:
        return ProcessState::kCreated;
    case syscall::ProcessState::kReady:
        return ProcessState::kReady;
    case syscall::ProcessState::kRunning:
        return ProcessState::kRunning;
    case syscall::ProcessState::kBlocked:
        return ProcessState::kBlocked;
    case syscall::ProcessState::kTerminated:
        return ProcessState::kTerminated;
    case syscall::ProcessState::kZombie:
        return ProcessState::kZombie;
    }
    return ProcessState::kUnknown;
}

[[nodiscard]] constexpr lib::StringView state_name(ProcessState state) {
    switch (state) {
    case ProcessState::kCreated:
        return "created";
    case ProcessState::kReady:
        return "ready";
    case ProcessState::kRunning:
        return "running";
    case ProcessState::kBlocked:
        return "blocked";
    case ProcessState::kTerminated:
        return "terminated";
    case ProcessState::kZombie:
        return "zombie";
    case ProcessState::kUnknown:
        return "unknown";
    }
    return "unknown";
}

// The longest process name, without its NUL.
inline constexpr size_t kMaxProcessNameLength = sizeof(syscall::ProcessRecord::m_name) - 1;

// What get_process_info() tells about a process.
struct ProcessInfo {
    ProcessId m_pid = 0;
    ProcessId m_parent = 0;  // 0: the kernel
    ProcessState m_state = ProcessState::kUnknown;
    uint32_t m_threads = 0;       // threads not yet freed
    uint32_t m_user_threads = 0;  // of those, threads that run in ring 3
    uint32_t m_children = 0;      // processes whose parent it is
    uint64_t m_cpu_time_ms = 0;
    uint64_t m_start_time_ms = 0;  // uptime_ms() when it was created
    char m_name[kMaxProcessNameLength + 1] = {};  // always NUL-terminated

    [[nodiscard]] constexpr lib::StringView name() const { return lib::StringView{m_name}; }
};

// A record the kernel filled, as a ProcessInfo. Never fails: an unknown state
// becomes kUnknown, and the name ends at its first NUL or after
// kMaxProcessNameLength characters, whichever comes first.
[[nodiscard]] constexpr ProcessInfo to_process_info(const syscall::ProcessRecord& record) {
    ProcessInfo info;
    info.m_pid = record.m_pid;
    info.m_parent = record.m_parent;
    info.m_state = to_process_state(record.m_state);
    info.m_threads = record.m_threads;
    info.m_user_threads = record.m_user_threads;
    info.m_children = record.m_children;
    info.m_cpu_time_ms = record.m_cpu_time_ms;
    info.m_start_time_ms = record.m_start_time_ms;
    for (size_t i = 0; i < kMaxProcessNameLength && record.m_name[i] != '\0'; ++i) {
        info.m_name[i] = record.m_name[i];
    }
    return info;
}

// get_process_info(pid): process `pid`, which must be the caller (0, or its
// own PID) or one of its children. kNotPermitted for another process that
// exists, kNotFound for a PID that does not. A ProcessId has 32 bits, so the
// ABI's refusal of a larger PID (kInvalidArgument) cannot happen here.
[[nodiscard]] Result<ProcessInfo> get_process_info(ProcessId pid);

// get_process_info() for the calling process.
[[nodiscard]] Result<ProcessInfo> self_info();

// The call as the ABI has it: the kernel's ProcessRecord for `pid` into
// `buffer`, which must hold sizeof(syscall::ProcessRecord) bytes
// (kInvalidArgument otherwise) and be writable memory of this program
// (kBadAddress otherwise). The record's size on success.
[[nodiscard]] Result<size_t> get_process_record(ProcessId pid, lib::Span<uint8_t> buffer);

}  // namespace valk::ulib
