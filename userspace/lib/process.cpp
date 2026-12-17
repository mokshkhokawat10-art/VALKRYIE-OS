// Process information (ROADMAP 8.5B) and programs (9.7): user/process.hpp.

#include "user/process.hpp"

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "syscall/abi.hpp"
#include "user/result.hpp"
#include "user/syscall.hpp"
#include "user/unistd.hpp"

namespace valk::ulib {

Result<size_t> get_process_record(ProcessId pid, lib::Span<uint8_t> buffer) {
    const int64_t raw = raw_syscall(syscall::Number::kGetProcessInfo, pid,
                                    reinterpret_cast<uintptr_t>(buffer.data()), buffer.size());
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    return static_cast<size_t>(raw);
}

Result<ProcessInfo> get_process_info(ProcessId pid) {
    // The kernel copies the record into this variable on the stack, once it
    // has checked that its pages are this program's and writable. Its address
    // goes to a function the compiler cannot see, so the compiler reads the
    // record anew after the call.
    syscall::ProcessRecord record{};
    const int64_t raw = raw_syscall(syscall::Number::kGetProcessInfo, pid,
                                    reinterpret_cast<uintptr_t>(&record), sizeof(record));
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    if (static_cast<uint64_t>(raw) != sizeof(record)) {
        return Error::kBadResult;
    }
    return to_process_info(record);
}

Result<ProcessInfo> self_info() {
    return get_process_info(0);
}

Result<ProcessId> spawn(const char* path, lib::Span<const char* const> arguments,
                        SpawnMode mode) {
    // An array of pointers is what the ABI wants: `count` addresses.
    const int64_t raw =
        raw_syscall(syscall::Number::kSpawn, reinterpret_cast<uintptr_t>(path),
                    reinterpret_cast<uintptr_t>(arguments.data()), arguments.size(),
                    mode == SpawnMode::kForeground ? syscall::kSpawnForeground : 0);
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    return static_cast<ProcessId>(raw);
}

namespace {

// wait() with `flags`: the raw result, and the record as `status` if a child ended.
[[nodiscard]] int64_t wait_call(ProcessId pid, uint64_t flags, ExitStatus& status) {
    syscall::ExitRecord record{};
    const int64_t raw = raw_syscall(syscall::Number::kWait, pid,
                                    reinterpret_cast<uintptr_t>(&record), sizeof(record), flags);
    if (raw > 0) {
        status.m_pid = record.m_pid;
        status.m_code = record.m_code;
        status.m_reason = static_cast<ExitReason>(record.m_reason);
        status.m_vector = record.m_vector;
        status.m_cpu_time_ms = record.m_cpu_time_ms;
    }
    return raw;
}

}  // namespace

Result<ExitStatus> wait(ProcessId pid) {
    ExitStatus status;
    const int64_t raw = wait_call(pid, 0, status);
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    if (raw == 0) {
        return Error::kBadResult;  // only for kWaitNoHang
    }
    return status;
}

Result<bool> try_wait(ProcessId pid, ExitStatus& status) {
    const int64_t raw = wait_call(pid, syscall::kWaitNoHang, status);
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    return raw > 0;
}

Result<ExitStatus> run(const char* path, lib::Span<const char* const> arguments) {
    const Result<ProcessId> pid = spawn(path, arguments, SpawnMode::kForeground);
    if (!pid.ok()) {
        return pid.error();
    }
    return wait(pid.value());
}

Result<Done> terminate(ProcessId pid, int32_t code) {
    const int64_t raw =
        raw_syscall(syscall::Number::kTerminate, pid, static_cast<uint32_t>(code));
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    return Done{};
}

}  // namespace valk::ulib
