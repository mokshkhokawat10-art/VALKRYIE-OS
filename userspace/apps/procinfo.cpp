// procinfo (ROADMAP 8.5B): process information. The program's own
// ProcessInfo, every field, checked where it can be; then its parent's,
// which the kernel refuses (a program may see only itself and its children).

#include "user/ulib.hpp"

using namespace valk;

int main() {
    const ulib::Result<ulib::ProcessInfo> self = ulib::self_info();
    ulib::require(self.ok(), "get_process_info(0) succeeds");
    const ulib::ProcessInfo& info = self.value();

    ulib::println("procinfo: pid %u, parent %u, state %s, threads %u (in ring 3: %u), children %u",
                  info.m_pid, info.m_parent, ulib::state_name(info.m_state), info.m_threads,
                  info.m_user_threads, info.m_children);
    ulib::println("procinfo: name \"%s\", CPU time %u ms, created at %u ms of uptime", info.name(),
                  info.m_cpu_time_ms, info.m_start_time_ms);

    ulib::require(info.m_pid == ulib::getpid(), "its PID is getpid()'s");
    ulib::require(info.m_state == ulib::ProcessState::kRunning, "it is running");
    ulib::require(info.m_threads == 1 && info.m_user_threads == 1, "one thread, in ring 3");
    ulib::require(info.m_children == 0, "no children");
    ulib::require(info.name() == "procinfo", "its name is \"procinfo\"");
    ulib::require(info.m_start_time_ms <= ulib::uptime_ms(), "it was created in the past");

    const ulib::Result<ulib::ProcessInfo> parent = ulib::get_process_info(info.m_parent);
    ulib::require(!parent.ok() && parent.error() == ulib::Error::kNotPermitted,
                  "its parent's record is refused");
    ulib::println("procinfo: get_process_info(%u), its parent's: %s (%d)", info.m_parent,
                  ulib::error_name(parent.error()), ulib::error_code(parent.error()));
    return 0;
}
