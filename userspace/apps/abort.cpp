// abort (ROADMAP 8.5B): the runtime's way out of a broken assumption. Using
// the value of a failed call's Result is a bug; the library does not hand out
// a meaningless value but aborts the program, which says why and exits with
// ulib::kAbortExitCode (127). The kernel's runner expects exactly that.

#include "user/ulib.hpp"

using namespace valk;

int main() {
    ulib::println("abort: get_process_info(60000) fails; using its value anyway");
    const ulib::Result<ulib::ProcessInfo> missing = ulib::get_process_info(60000);
    const ulib::ProcessInfo& info = missing.value();  // aborts the program
    ulib::println("abort: FAILED: value() returned, PID %u", info.m_pid);
    return 1;
}
