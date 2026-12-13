// Process information (ROADMAP 8.5B, user/process.hpp).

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

}  // namespace valk::ulib
