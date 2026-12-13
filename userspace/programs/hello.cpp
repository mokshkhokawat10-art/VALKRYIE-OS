// hello (ROADMAP 8.6): the first ELF executable. A welcome message and its
// PID, from /bin/hello, which the ELF loader read from the file system and
// loaded into a process of its own. Built like every program in
// userspace/programs/: against the user-space library, linked by
// linker/user_elf.ld into a static ELF64 executable.

#include "user/ulib.hpp"

using namespace valk;

namespace {

constexpr char kWelcome[] = "Welcome to VALKRYIE OS!";

// A function of its own, to show where the code segment is.
[[nodiscard]] ulib::ProcessId ask_pid() {
    return ulib::getpid();
}

}  // namespace

int main() {
    const ulib::ProcessId pid = ask_pid();
    ulib::require(pid != 0, "getpid() gives a PID");
    ulib::println("hello: %s I am /bin/hello, an ELF64 executable, running in ring 3 as "
                  "process %u.",
                  kWelcome, pid);

    constexpr lib::StringView kLine = "hello: this line went through write() on its own\n";
    const ulib::Result<size_t> written = ulib::write(kLine);
    ulib::require(written.ok() && written.value() == kLine.size(),
                  "write() reports the whole line");

    ulib::ProcessId (*const function)() = &ask_pid;
    ulib::println("hello: write() returned %u; my code is at %p and my read-only data at %p, "
                  "where my ELF file put them",
                  written.value(), function, static_cast<const void*>(kWelcome));
    ulib::println("hello: goodbye from process %u", pid);
    return 0;
}
