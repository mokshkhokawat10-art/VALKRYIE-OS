// The system calls (ROADMAP 8.5A, syscall/abi.hpp), but those on files
// (file_calls.cpp), programs (process_calls.cpp) and the keyboard
// (input_calls.cpp). Each runs in the calling thread with interrupts on and acts
// on the caller's own process only. User memory is reached through
// vmm::copy_from_user() and copy_to_user() alone.

#include "calls.hpp"

#include <stddef.h>
#include <stdint.h>

#include "core/log.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "memory/address.hpp"
#include "memory/address_space.hpp"
#include "memory/user_access.hpp"
#include "memory/vmm.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"
#include "sys/console.hpp"
#include "sys/fs.hpp"
#include "syscall/abi.hpp"
#include "time/timer.hpp"

namespace valk::syscall::calls {

namespace {

// write(): bytes copied and shown per step, on the kernel stack.
constexpr size_t kWriteChunk = 128;

// write(): what the console shows for `byte`. Printable ASCII, '\n' and '\t'
// as they are; anything else, control characters and escape sequences
// included, as '?', so a program cannot move the cursor or restyle the screen.
[[nodiscard]] char console_char(uint8_t byte) {
    if ((byte >= 0x20 && byte < 0x7F) || byte == '\n' || byte == '\t') {
        return static_cast<char>(byte);
    }
    return '?';
}

[[nodiscard]] ProcessState abi_state(proc::ProcessState state) {
    switch (state) {
    case proc::ProcessState::kCreated:
        return ProcessState::kCreated;
    case proc::ProcessState::kReady:
        return ProcessState::kReady;
    case proc::ProcessState::kRunning:
        return ProcessState::kRunning;
    case proc::ProcessState::kBlocked:
        return ProcessState::kBlocked;
    case proc::ProcessState::kTerminated:
        return ProcessState::kTerminated;
    case proc::ProcessState::kZombie:
        return ProcessState::kZombie;
    }
    return ProcessState::kTerminated;
}

// The permitted part of `info`: no addresses, no fault details, no memory use.
[[nodiscard]] ProcessRecord to_record(const proc::ProcessInfo& info) {
    ProcessRecord record{};
    record.m_pid = info.m_pid;
    record.m_parent = info.m_parent;
    record.m_state = static_cast<uint8_t>(abi_state(info.m_state));
    record.m_threads = info.m_threads;
    record.m_user_threads = info.m_user_threads;
    record.m_children = info.m_children;
    record.m_cpu_time_ms = timer::ticks_to_ms(info.m_cpu_ticks);
    record.m_start_time_ms = timer::ticks_to_ms(info.m_created_tick);
    static_assert(sizeof(record.m_name) >= sizeof(info.m_name), "a process name fits");
    for (size_t i = 0; i + 1 < sizeof(info.m_name) && info.m_name[i] != '\0'; ++i) {
        record.m_name[i] = info.m_name[i];
    }
    return record;
}

[[nodiscard]] int64_t as_result(uint64_t value) {
    return static_cast<int64_t>(value);
}

}  // namespace

int64_t exit(const Arguments& args) {
    const auto code = static_cast<int32_t>(static_cast<uint32_t>(args[0]));
    const proc::ProcessId pid = proc::current_pid();
    // Only ring-3 threads make system calls, and none is in process 0; the
    // kernel's process never ends.
    if (pid == proc::kKernelPid) {
        return kErrorNotPermitted;
    }
    if (proc::ProcessInfo info; !proc::find(pid, info) || !info.m_quiet_exit) {
        log::info("user: process %u exits with code %d", pid, code);
    }
    proc::exit(code);
}

int64_t write(const Arguments& args) {
    if (args[0] != kChannelConsole) {
        return write_file(args);
    }
    if (sys::is_redirected(sys::Stream::kOutput)) {
        return write_stream(args);  // a file or a pipe: the bytes as they are (ROADMAP 9.8)
    }
    const mm::VirtAddr buffer{static_cast<uintptr_t>(args[1])};
    const uint64_t length = args[2] < kMaxWriteLength ? args[2] : kMaxWriteLength;
    const vmm::AddressSpace& space = proc::current_address_space();
    // The whole range first, so that a bad buffer writes nothing. Each chunk's
    // copy checks its pages again, under the guard that covers the copy.
    if (vmm::check_user_range(space, buffer, length, 0) != vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    uint64_t done = 0;
    while (done < length) {
        const size_t chunk = length - done < kWriteChunk ? static_cast<size_t>(length - done)
                                                         : kWriteChunk;
        uint8_t raw[kWriteChunk];
        // is_user_range() passed for the whole range, so buffer + done cannot wrap.
        if (vmm::copy_from_user(space, mm::VirtAddr{buffer.value() + done},
                                lib::Span<uint8_t>{raw, chunk}) != vmm::Status::kOk) {
            // The mapping changed after the check: what was written stays.
            return done > 0 ? as_result(done) : kErrorBadAddress;
        }
        char text[kWriteChunk];
        for (size_t i = 0; i < chunk; ++i) {
            text[i] = console_char(raw[i]);
        }
        sys::write_console(lib::StringView{text, chunk});
        done += chunk;
    }
    return as_result(done);
}

int64_t get_pid(const Arguments&) {
    return as_result(proc::current_pid());
}

int64_t yield(const Arguments&) {
    sched::yield();
    return 0;
}

int64_t uptime(const Arguments&) {
    return as_result(timer::uptime_ms());
}

int64_t get_process_info(const Arguments& args) {
    const proc::ProcessId self = proc::current_pid();
    if (args[0] > 0xFFFF'FFFF) {
        return kErrorInvalidArgument;
    }
    const proc::ProcessId pid = args[0] == 0 ? self : static_cast<proc::ProcessId>(args[0]);
    const mm::VirtAddr buffer{static_cast<uintptr_t>(args[1])};
    if (args[2] < sizeof(ProcessRecord)) {
        return kErrorInvalidArgument;
    }
    proc::ProcessInfo info;
    if (!proc::find(pid, info)) {
        return kErrorNotFound;
    }
    // Its own process and its children: nothing about any other.
    if (info.m_pid != self && info.m_parent != self) {
        return kErrorNotPermitted;
    }
    const ProcessRecord record = to_record(info);
    const lib::Span<const uint8_t> bytes{reinterpret_cast<const uint8_t*>(&record),
                                         sizeof(record)};
    if (vmm::copy_to_user(proc::current_address_space(), buffer, bytes) != vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    return as_result(sizeof(record));
}

}  // namespace valk::syscall::calls
