// errors (ROADMAP 8.5B): error handling. Each call below fails; its Result
// holds the Error, which has a name and the kernel's code. Nothing is thrown,
// nothing is left in a global, and the program goes on after each one.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "syscall/abi.hpp"
#include "user/ulib.hpp"

using namespace valk;

namespace {

// The start of the kernel's direct map of physical memory: kernel memory,
// which a program can neither read nor write.
constexpr uintptr_t kKernelAddress = 0xFFFF800000000000;

template <typename T>
void expect(const ulib::Result<T>& result, ulib::Error expected, lib::StringView what) {
    ulib::require(!result.ok() && result.error() == expected, what);
    ulib::println("errors: %s: %s (%d)", what, ulib::error_name(result.error()),
                  ulib::error_code(result.error()));
}

}  // namespace

int main() {
    expect(ulib::write(2, "x", 1), ulib::Error::kInvalidArgument,
           "write() to channel 2, which does not exist");
    expect(ulib::write(syscall::kChannelConsole, nullptr, 8), ulib::Error::kBadAddress,
           "write() from a null pointer");
    // Deliberately an address the program does not own: the kernel must refuse it.
    expect(ulib::write(syscall::kChannelConsole, reinterpret_cast<const void*>(kKernelAddress), 8),
           ulib::Error::kBadAddress, "write() from kernel memory");
    expect(ulib::get_process_info(60000), ulib::Error::kNotFound,
           "get_process_info(60000), a PID nobody has");

    uint8_t short_buffer[sizeof(syscall::ProcessRecord) - 1] = {};
    expect(ulib::get_process_record(0, short_buffer), ulib::Error::kInvalidArgument,
           "get_process_record() into 63 bytes");
    expect(ulib::get_process_record(
               0, lib::Span<uint8_t>{reinterpret_cast<uint8_t*>(kKernelAddress),
                                     sizeof(syscall::ProcessRecord)}),
           ulib::Error::kBadAddress, "get_process_record() into kernel memory");
    expect(ulib::to_result(ulib::raw_syscall(1000)), ulib::Error::kNoSuchCall,
           "raw_syscall(1000), a call the kernel does not have");

    const size_t fallback = ulib::write(2, "x", 1).value_or(0);
    ulib::require(fallback == 0, "value_or() gives the fallback for a failed call");
    ulib::println("errors: value_or(0) of the failed write() is %u; all 7 errors named, and the "
                  "program goes on",
                  fallback);
    return 0;
}
