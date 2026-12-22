#pragma once

// Results of system calls in the user-space library (ROADMAP 8.5B,
// ARCHITECTURE.md §9). A call that can fail returns Result<T>: its value, or
// the Error the kernel gave. No exceptions and no errno: the error travels
// with the result, and [[nodiscard]] makes the compiler insist that the result
// is looked at.

#include <stdint.h>

#include "lib/string_view.hpp"
#include "syscall/abi.hpp"

namespace valk::ulib {

// Why a call failed: the kernel's negative result (syscall/abi.hpp), kept as
// it is, so that a code this library has no name for still compares and
// prints.
enum class Error : int64_t {
    kNoSuchCall = syscall::kErrorNoSuchCall,            // -1
    kInvalidArgument = syscall::kErrorInvalidArgument,  // -2
    kBadAddress = syscall::kErrorBadAddress,            // -3
    kNotPermitted = syscall::kErrorNotPermitted,        // -4
    kNotFound = syscall::kErrorNotFound,                // -5
    // Files (ROADMAP 9.6).
    kBadDescriptor = syscall::kErrorBadDescriptor,  // -6
    kTooManyFiles = syscall::kErrorTooManyFiles,    // -7
    kNotDirectory = syscall::kErrorNotDirectory,    // -8
    kIsDirectory = syscall::kErrorIsDirectory,      // -9
    kNameTooLong = syscall::kErrorNameTooLong,      // -10
    kReadOnly = syscall::kErrorReadOnly,            // -11
    kNoSpace = syscall::kErrorNoSpace,              // -12
    kFileTooLarge = syscall::kErrorFileTooLarge,    // -13
    kBusy = syscall::kErrorBusy,                    // -14
    kIo = syscall::kErrorIo,                        // -15
    kCorrupt = syscall::kErrorCorrupt,              // -16
    kNoMemory = syscall::kErrorNoMemory,            // -17
    kNotSupported = syscall::kErrorNotSupported,    // -18
    // Programs (ROADMAP 9.7).
    kNotExecutable = syscall::kErrorNotExecutable,        // -19
    kTooManyProcesses = syscall::kErrorTooManyProcesses,  // -20
    kNotForeground = syscall::kErrorNotForeground,        // -21
    // Directories and pipes (ROADMAP 9.8).
    kBrokenPipe = syscall::kErrorBrokenPipe,    // -22
    kExists = syscall::kErrorExists,            // -23
    kNotEmpty = syscall::kErrorNotEmpty,        // -24
    kCrossDevice = syscall::kErrorCrossDevice,  // -25
    // Networking (ROADMAP 12).
    kTimedOut = syscall::kErrorTimedOut,              // -26
    kUnreachable = syscall::kErrorUnreachable,        // -27
    kRefused = syscall::kErrorRefused,                // -28
    kReset = syscall::kErrorReset,                    // -29
    kNotConnected = syscall::kErrorNotConnected,      // -30
    kAddressInUse = syscall::kErrorAddressInUse,      // -31
    kHostNotFound = syscall::kErrorHostNotFound,      // -32
    kMessageTooLong = syscall::kErrorMessageTooLong,  // -33
    // The library's own: the kernel's answer is not of the form the call
    // promises, so kernel and library disagree about the ABI.
    kBadResult = -4096,
};

// The kernel's code for `error`: the negative value the call returned.
[[nodiscard]] constexpr int64_t error_code(Error error) {
    return static_cast<int64_t>(error);
}

[[nodiscard]] constexpr lib::StringView error_name(Error error) {
    switch (error) {
    case Error::kNoSuchCall:
        return "no such call";
    case Error::kInvalidArgument:
        return "invalid argument";
    case Error::kBadAddress:
        return "bad address";
    case Error::kNotPermitted:
        return "not permitted";
    case Error::kNotFound:
        return "not found";
    case Error::kBadDescriptor:
        return "bad descriptor";
    case Error::kTooManyFiles:
        return "too many open files";
    case Error::kNotDirectory:
        return "not a directory";
    case Error::kIsDirectory:
        return "is a directory";
    case Error::kNameTooLong:
        return "name too long";
    case Error::kReadOnly:
        return "read-only file system";
    case Error::kNoSpace:
        return "no space left";
    case Error::kFileTooLarge:
        return "file too large";
    case Error::kBusy:
        return "busy";
    case Error::kIo:
        return "I/O error";
    case Error::kCorrupt:
        return "file system corrupted";
    case Error::kNoMemory:
        return "out of memory";
    case Error::kNotSupported:
        return "not supported";
    case Error::kNotExecutable:
        return "not an executable program";
    case Error::kTooManyProcesses:
        return "too many processes";
    case Error::kNotForeground:
        return "not in the foreground";
    case Error::kBrokenPipe:
        return "broken pipe";
    case Error::kExists:
        return "already exists";
    case Error::kNotEmpty:
        return "directory not empty";
    case Error::kCrossDevice:
        return "cannot move between file systems";
    case Error::kTimedOut:
        return "timed out";
    case Error::kUnreachable:
        return "network unreachable";
    case Error::kRefused:
        return "connection refused";
    case Error::kReset:
        return "connection reset";
    case Error::kNotConnected:
        return "not connected";
    case Error::kAddressInUse:
        return "address in use";
    case Error::kHostNotFound:
        return "host not found";
    case Error::kMessageTooLong:
        return "message too long";
    case Error::kBadResult:
        return "unexpected result";
    }
    return "unknown error";
}

namespace detail {

// Result::value() of a failed call: a bug in the program, which is aborted
// (userspace/lib/runtime.cpp).
[[noreturn]] void value_of_failed_result(Error error);

}  // namespace detail

// A value of type T or an Error. T must be default-constructible and
// copyable; the library uses integers and ProcessInfo.
template <typename T>
class [[nodiscard]] Result {
public:
    // Both implicit, so that a function can `return value;` or
    // `return Error::kNotFound;`.
    constexpr Result(T value) : m_value(value) {}
    constexpr Result(Error error) : m_error(error), m_failed(true) {}

    [[nodiscard]] constexpr bool ok() const { return !m_failed; }
    constexpr explicit operator bool() const { return !m_failed; }

    // The value. Precondition: ok(). Otherwise the program is aborted rather
    // than handed a meaningless value.
    [[nodiscard]] constexpr const T& value() const {
        if (m_failed) {
            detail::value_of_failed_result(m_error);
        }
        return m_value;
    }

    // The value, or `fallback` if the call failed.
    [[nodiscard]] constexpr T value_or(T fallback) const { return m_failed ? fallback : m_value; }

    // Why the call failed. Meaningful only when !ok().
    [[nodiscard]] constexpr Error error() const { return m_error; }

private:
    T m_value{};
    Error m_error{};
    bool m_failed = false;
};

// The value of a call that has nothing to return but that it succeeded:
// Result<Done>.
struct Done {};

// A raw system-call result (raw_syscall() in user/syscall.hpp) as a Result: a
// negative value is the Error, any other the value.
[[nodiscard]] constexpr Result<uint64_t> to_result(int64_t raw) {
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    return static_cast<uint64_t>(raw);
}

}  // namespace valk::ulib
