// getpid (ROADMAP 8.5B): PID retrieval. getpid() and get_process_info() agree
// on the PID. main() returns it, the runtime passes it to exit(), and so it
// becomes the exit code, which the kernel's runner compares with the PID it
// started the program as.

#include "user/ulib.hpp"

using namespace valk;

int main() {
    const ulib::ProcessId pid = ulib::getpid();
    ulib::require(pid != 0, "getpid() is not 0, the kernel's");

    const ulib::Result<ulib::ProcessInfo> self = ulib::self_info();
    ulib::require(self.ok() && self.value().m_pid == pid, "get_process_info(0) has the same PID");
    const ulib::Result<ulib::ProcessInfo> by_pid = ulib::get_process_info(pid);
    ulib::require(by_pid.ok() && by_pid.value().m_pid == pid,
                  "get_process_info(own PID) has the same PID");

    ulib::println("getpid: getpid() = %u; get_process_info(0) and get_process_info(%u) agree; "
                  "main() returns it as the exit code",
                  pid, pid);
    return static_cast<int>(pid);
}
