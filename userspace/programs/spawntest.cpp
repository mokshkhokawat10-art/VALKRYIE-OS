// spawntest (ROADMAP 9.7): checks spawn(), wait(), terminate() and the keyboard
// calls against what the ABI promises, refusals included, and prints one line per
// group. Exit code 0 if all hold; the first that does not aborts it (127).
// Harmless: it starts and ends children of its own and changes no file.

#include "user/ulib.hpp"

using namespace valk;

namespace {

using ulib::Error;
using ulib::ExitReason;
using ulib::ExitStatus;
using ulib::ProcessId;

constexpr const char* kArgs = "/bin/args";
constexpr const char* kSpin = "/bin/spin";
constexpr uint64_t kKernelAddress = 0xFFFF'8000'0000'0000;
constexpr uint32_t kRepeats = 100;  // more than there are processes or kernel stacks
// "spawntest child" ends at once with this code, for check_repetition().
constexpr lib::StringView kChildArgument = "child";
constexpr int32_t kChildExitCode = 7;

// The children of the process-limit check.
constinit ProcessId g_children[64] = {};
// An argument text of the longest size and more.
constinit char g_long[syscall::kMaxArgumentBytes + 16] = {};

[[nodiscard]] ProcessId spawn_or_abort(const char* path,
                                       lib::Span<const char* const> arguments = {}) {
    const ulib::Result<ProcessId> pid = ulib::spawn(path, arguments);
    if (!pid.ok()) {
        ulib::println("spawntest: spawn(%s): %s", path, ulib::error_name(pid.error()));
        ulib::abort("a program did not start");
    }
    return pid.value();
}

[[nodiscard]] ExitStatus wait_or_abort(ProcessId pid) {
    const ulib::Result<ExitStatus> status = ulib::wait(pid);
    if (!status.ok()) {
        ulib::println("spawntest: wait(%u): %s", pid, ulib::error_name(status.error()));
        ulib::abort("wait() failed");
    }
    ulib::require(status.value().m_pid == pid, "wait() reports the child it was asked for");
    return status.value();
}

template <typename T>
void refused(const ulib::Result<T>& result, Error expected, lib::StringView what) {
    if (result.ok() || result.error() != expected) {
        ulib::println("spawntest: %s: got %s, expected %s", what,
                      result.ok() ? lib::StringView{"success"} : ulib::error_name(result.error()),
                      ulib::error_name(expected));
        ulib::abort("a call was not refused as it should be");
    }
}

[[nodiscard]] ulib::Result<uint64_t> raw(syscall::Number number, uint64_t a1, uint64_t a2,
                                         uint64_t a3, uint64_t a4 = 0) {
    return ulib::to_result(ulib::raw_syscall(number, a1, a2, a3, a4));
}

[[nodiscard]] uint64_t address_of(const void* pointer) {
    return reinterpret_cast<uintptr_t>(pointer);
}

void check_statuses() {
    const char* const three[] = {"one", "two words", ""};
    const ProcessId args = spawn_or_abort(kArgs, three);
    const ExitStatus exited = wait_or_abort(args);
    ulib::require(exited.m_reason == ExitReason::kExited && exited.m_code == 3,
                  "args returns the number of its arguments");
    refused(ulib::wait(args), Error::kNotFound, "a second wait() for the same child");

    const ExitStatus crashed = wait_or_abort(spawn_or_abort("/bin/perms"));
    ulib::require(crashed.m_reason == ExitReason::kFaulted && crashed.m_vector == 14 &&
                      crashed.m_code == 142,
                  "perms ends with a page fault");

    const ProcessId spin = spawn_or_abort(kSpin);
    ExitStatus status;
    const ulib::Result<bool> ended = ulib::try_wait(spin, status);
    ulib::require(ended.ok() && !ended.value(), "spin runs on");
    ulib::require(ulib::terminate(spin).ok(), "a child can be ended");
    status = wait_or_abort(spin);
    ulib::require(status.m_reason == ExitReason::kTerminated &&
                      status.m_code == syscall::kExitKilled,
                  "terminate()'s code arrives");
    ulib::println("spawntest: exit code, fault and termination reported");
}

void check_refusals() {
    refused(ulib::spawn("/bin/nothing"), Error::kNotFound, "a file that does not exist");
    refused(ulib::spawn("/bin"), Error::kIsDirectory, "a directory");
    refused(ulib::spawn("/etc/motd"), Error::kNotExecutable, "a text file");
    refused(ulib::spawn("bin/args"), Error::kInvalidArgument, "a relative path");
    refused(ulib::spawn(nullptr), Error::kBadAddress, "no path");
    refused(raw(syscall::Number::kSpawn, kKernelAddress, 0, 0), Error::kBadAddress,
            "a path in kernel memory");
    refused(raw(syscall::Number::kSpawn, address_of(kArgs), kKernelAddress, 1),
            Error::kBadAddress, "an argument list in kernel memory");
    const uint64_t bad_text[] = {kKernelAddress};
    refused(raw(syscall::Number::kSpawn, address_of(kArgs), address_of(bad_text), 1),
            Error::kBadAddress, "an argument in kernel memory");
    refused(raw(syscall::Number::kSpawn, address_of(kArgs), 0, 0, 2), Error::kInvalidArgument,
            "an unknown flag");

    const char* many[syscall::kMaxProgramArguments + 1];
    for (const char*& one : many) {
        one = "x";
    }
    refused(ulib::spawn(kArgs, many), Error::kInvalidArgument, "16 arguments");
    for (size_t i = 0; i + 1 < sizeof(g_long); ++i) {
        g_long[i] = 'x';
    }
    const char* const too_long[] = {g_long};
    refused(ulib::spawn(kArgs, too_long), Error::kInvalidArgument, "2 KiB of text");

    refused(ulib::wait(ulib::kAnyChild), Error::kNotFound, "wait() without children");
    refused(ulib::wait(60'000), Error::kNotFound, "wait() for no process");
    refused(ulib::wait(ulib::getpid()), Error::kNotPermitted, "wait() for itself");
    refused(ulib::terminate(ulib::getpid()), Error::kNotPermitted, "ending itself this way");
    refused(ulib::terminate(0), Error::kInvalidArgument, "ending the kernel");
    const ulib::Result<ulib::ProcessInfo> self = ulib::self_info();
    if (self.ok() && self.value().m_parent != 0) {
        refused(ulib::terminate(self.value().m_parent), Error::kNotPermitted,
                "ending the parent");
    }

    // A bad buffer does not cost the exit status.
    const ProcessId child = spawn_or_abort("/bin/args");
    refused(raw(syscall::Number::kWait, child, kKernelAddress, sizeof(syscall::ExitRecord)),
            Error::kBadAddress, "wait() into kernel memory");
    ulib::require(wait_or_abort(child).m_code == 0, "its status is still there");
    ulib::println("spawntest: bad paths, arguments, PIDs and pointers refused");
}

void check_background_input() {
    // keys returns 3 if the keyboard is not its own.
    const ExitStatus keys = wait_or_abort(spawn_or_abort("/bin/keys"));
    ulib::require(keys.m_reason == ExitReason::kExited && keys.m_code == 3,
                  "a program in the background gets no keys");
    ulib::println("spawntest: no keyboard in the background");
}

void check_limit() {
    size_t count = 0;
    Error error{};
    for (; count < sizeof(g_children) / sizeof(g_children[0]); ++count) {
        const ulib::Result<ProcessId> pid = ulib::spawn(kSpin);
        if (!pid.ok()) {
            error = pid.error();
            break;
        }
        g_children[count] = pid.value();
    }
    const bool limited = error == Error::kTooManyProcesses;
    for (size_t i = 0; i < count; ++i) {
        ulib::require(ulib::terminate(g_children[i]).ok(), "each can be ended");
    }
    for (size_t i = 0; i < count; ++i) {
        const ulib::Result<ExitStatus> status = ulib::wait(ulib::kAnyChild);
        ulib::require(status.ok() && status.value().m_code == syscall::kExitKilled,
                      "each is reported");
    }
    ulib::require(limited, "the kernel limits the number of programs");
    ulib::println("spawntest: %u children at once, one more refused, all ended", count);
}

void check_repetition() {
    const char* const child[] = {kChildArgument.data()};
    for (uint32_t i = 0; i < kRepeats; ++i) {
        const ProcessId pid = spawn_or_abort(ulib::arg(0), child);
        ulib::require(wait_or_abort(pid).m_code == kChildExitCode, "the child's code");
    }
    ulib::println("spawntest: %u more, one after another", kRepeats);
}

}  // namespace

int main() {
    if (ulib::argc() == 2 && lib::StringView{ulib::arg(1)} == kChildArgument) {
        return kChildExitCode;
    }
    check_statuses();
    check_refusals();
    check_background_input();
    check_limit();
    check_repetition();
    ulib::println("spawntest: all checks passed");
    return 0;
}
