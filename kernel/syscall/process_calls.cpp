// The system calls on programs (ROADMAP 9.7, syscall/abi.hpp): spawn, wait and
// terminate. They check and copy what comes from user memory and then call the
// process services (sys/process.hpp), which the shell uses too. A program may
// wait for and end its own children, nothing else.

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "calls.hpp"
#include "exec/loader.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "memory/address.hpp"
#include "memory/address_space.hpp"
#include "memory/heap.hpp"
#include "memory/user_access.hpp"
#include "memory/vmm.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"
#include "sys/process.hpp"
#include "syscall/abi.hpp"

namespace valk::syscall::calls {

namespace {

static_assert(kMaxProgramArguments + 1 == exec::kMaxArguments &&
                  kMaxArgumentBytes == exec::kMaxArgumentBytes,
              "the ABI's argument limits are the loader's");
static_assert(kExitInterrupted == proc::kInterruptExitCode && kExitKilled == proc::kKillExitCode,
              "the ABI's exit codes are the process manager's");

// What spawn() copies from the caller before it looks at any of it: the program
// cannot change it under the loader. Too big for a kernel stack.
struct SpawnRequest {
    char m_path[kMaxPathLength + 1] = {};
    char m_text[kMaxArgumentBytes] = {};
    lib::StringView m_arguments[kMaxProgramArguments];
};

// Owns a SpawnRequest, or nullptr without memory for it.
class RequestBlock {
public:
    RequestBlock() : m_request(heap::create<SpawnRequest>()) {}
    ~RequestBlock() { heap::destroy(m_request); }
    RequestBlock(const RequestBlock&) = delete;
    RequestBlock& operator=(const RequestBlock&) = delete;

    [[nodiscard]] SpawnRequest* get() const { return m_request; }

private:
    SpawnRequest* m_request;
};

// The caller's `count` argument strings into `request`: 0, or an error.
[[nodiscard]] int64_t take_arguments(uint64_t address, size_t count, SpawnRequest& request) {
    const vmm::AddressSpace& space = proc::current_address_space();
    const mm::VirtAddr array{static_cast<uintptr_t>(address)};
    // The whole array first: the addresses computed below cannot wrap then.
    if (vmm::check_user_range(space, array, count * sizeof(uint64_t), 0) != vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    size_t used = 0;
    for (size_t i = 0; i < count; ++i) {
        uint64_t text = 0;
        if (vmm::copy_from_user(space, mm::VirtAddr{array.value() + i * sizeof(text)},
                                {reinterpret_cast<uint8_t*>(&text), sizeof(text)}) !=
            vmm::Status::kOk) {
            return kErrorBadAddress;
        }
        const lib::Span<char> room =
            lib::Span<char>{request.m_text}.subspan(used, sizeof(request.m_text));
        if (room.empty()) {
            return kErrorInvalidArgument;
        }
        size_t length = 0;
        if (vmm::copy_string_from_user(space, mm::VirtAddr{static_cast<uintptr_t>(text)}, room,
                                       length) != vmm::Status::kOk) {
            return kErrorBadAddress;
        }
        if (length >= room.size()) {
            return kErrorInvalidArgument;  // no NUL in what is left: too long together
        }
        request.m_arguments[i] = lib::StringView{room.data(), length};
        used += length + 1;
    }
    return 0;
}

// Whether an argument can be a PID; 0 means something else to each call.
[[nodiscard]] constexpr bool is_pid(uint64_t value) {
    return value < proc::kAnyChild;
}

[[nodiscard]] ExitRecord to_record(const sys::ProcessExit& exit) {
    ExitRecord record{};
    record.m_pid = exit.m_pid;
    record.m_code = exit.m_code;
    switch (exit.m_reason) {
    case sys::ExitReason::kExited:
        record.m_reason = static_cast<uint8_t>(ExitReason::kExited);
        break;
    case sys::ExitReason::kTerminated:
        record.m_reason = static_cast<uint8_t>(ExitReason::kTerminated);
        break;
    case sys::ExitReason::kFaulted:
        record.m_reason = static_cast<uint8_t>(ExitReason::kFaulted);
        record.m_vector = exit.m_vector;
        break;
    }
    record.m_cpu_time_ms = exit.m_cpu_time_ms;
    return record;
}

}  // namespace

int64_t spawn(const Arguments& args) {
    if (args[2] > kMaxProgramArguments || (args[3] & ~kSpawnForeground) != 0) {
        return kErrorInvalidArgument;
    }
    const auto count = static_cast<size_t>(args[2]);
    // A Ctrl+C or a terminate() in the middle ends the caller only once it has
    // given back what it allocated, here and in the loader (ROADMAP 9.6).
    const sched::TerminationHold hold;
    const RequestBlock block;
    SpawnRequest* const request = block.get();
    if (request == nullptr) {
        return kErrorNoMemory;
    }
    size_t length = 0;
    if (vmm::copy_string_from_user(proc::current_address_space(),
                                   mm::VirtAddr{static_cast<uintptr_t>(args[0])}, request->m_path,
                                   length) != vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    if (length > kMaxPathLength) {
        return kErrorNameTooLong;
    }
    if (length == 0) {
        return kErrorInvalidArgument;
    }
    // A relative path starts at the caller's current directory (ROADMAP 9.8).
    if (const int64_t error = take_arguments(args[1], count, *request); error != 0) {
        return error;
    }
    sys::ProcessId pid = 0;
    const sys::Status status = sys::start_executable(
        lib::StringView{request->m_path, length}, {request->m_arguments, count},
        (args[3] & kSpawnForeground) != 0 ? sys::kRunForeground : 0, pid);
    return status == sys::Status::kOk ? static_cast<int64_t>(pid) : error_of(status);
}

int64_t wait(const Arguments& args) {
    if (!is_pid(args[0]) || args[2] < sizeof(ExitRecord) || (args[3] & ~kWaitNoHang) != 0) {
        return kErrorInvalidArgument;
    }
    const sys::ProcessId pid =
        args[0] == 0 ? sys::kAnyProcess : static_cast<sys::ProcessId>(args[0]);
    const vmm::AddressSpace& space = proc::current_address_space();
    const mm::VirtAddr buffer{static_cast<uintptr_t>(args[1])};
    // Before the exit status is taken: it is told only once. The program's one
    // thread is here, so the pages stay as they are.
    if (vmm::check_user_range(space, buffer, sizeof(ExitRecord), vmm::kUserAccessWrite) !=
        vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    sys::ProcessExit exit;
    const bool poll = (args[3] & kWaitNoHang) != 0;
    const sys::Status status = poll ? sys::poll_process(pid, exit) : sys::wait_process(pid, exit);
    if (poll && status == sys::Status::kBusy) {
        return 0;
    }
    if (status != sys::Status::kOk) {
        return error_of(status);
    }
    const ExitRecord record = to_record(exit);
    if (vmm::copy_to_user(space, buffer,
                          {reinterpret_cast<const uint8_t*>(&record), sizeof(record)}) !=
        vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    return static_cast<int64_t>(record.m_pid);
}

int64_t terminate(const Arguments& args) {
    if (!is_pid(args[0]) || args[0] == 0) {
        return kErrorInvalidArgument;
    }
    const auto pid = static_cast<proc::ProcessId>(args[0]);
    const auto code = static_cast<int32_t>(static_cast<uint32_t>(args[1]));
    const arch::InterruptGuard guard;  // the PID stays this process's
    proc::ProcessInfo info;
    if (!proc::find(pid, info)) {
        return kErrorNotFound;
    }
    if (info.m_parent != proc::current_pid()) {
        return kErrorNotPermitted;
    }
    // A child that has ended already keeps its exit status.
    return proc::terminate(pid, code) == proc::Status::kOk ? 0 : kErrorNotPermitted;
}

}  // namespace valk::syscall::calls
