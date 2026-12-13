// The user-space runtime (ROADMAP 8.5B, user/runtime.hpp): from crt0 to main()
// and back to the kernel, and the way out of a broken assumption.

#include "user/runtime.hpp"

#include <stdint.h>

#include "lib/string_view.hpp"
#include "user/console.hpp"
#include "user/process.hpp"
#include "user/result.hpp"
#include "user/unistd.hpp"

// Called by _start (crt0.asm), the program's entry point, on an aligned stack.
extern "C" [[noreturn]] void valk_runtime_start();

extern "C" void valk_runtime_start() {
    valk::ulib::exit(main());
}

namespace valk::ulib {

void abort(lib::StringView reason) {
    // The name and PID tell which program it was among several that print.
    if (const Result<ProcessInfo> self = self_info(); self.ok()) {
        println("%s (process %u): aborted: %s", self.value().name(), self.value().m_pid, reason);
    } else {
        println("process %u: aborted: %s", getpid(), reason);
    }
    exit(kAbortExitCode);
}

namespace detail {

void value_of_failed_result(Error error) {
    println("Result::value() of a failed call: %s (%d)", error_name(error), error_code(error));
    abort("the value of a failed call was used");
}

}  // namespace detail

}  // namespace valk::ulib
