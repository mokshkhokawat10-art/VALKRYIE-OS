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

// A raw system-call result (raw_syscall() in user/syscall.hpp) as a Result: a
// negative value is the Error, any other the value.
[[nodiscard]] constexpr Result<uint64_t> to_result(int64_t raw) {
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    return static_cast<uint64_t>(raw);
}

}  // namespace valk::ulib
