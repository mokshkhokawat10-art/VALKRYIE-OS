// procdemo (ROADMAP 8.6): independent processes. The demonstration starts
// three copies of /bin/procdemo at once. Each loads the same ELF file into an
// address space of its own: its globals are at the same virtual address in
// every copy, yet each copy sees only its own values. Each writes its PID
// there, then yields to the others for a few rounds, checking each time that
// its values are still its own, and exits with its PID.

#include "user/ulib.hpp"

using namespace valk;

namespace {

constexpr uint32_t kRounds = 5;
constexpr uint64_t kRoundMs = 20;
constexpr size_t kPatternWords = 512;  // one page

// .bss: zero until the program writes them.
constinit uint64_t g_owner = 0;
constinit uint64_t g_pattern[kPatternWords] = {};
// .data: the same initial value in every copy, from the file.
constinit uint32_t g_rounds_done = 0xFFFFFFFF;

[[nodiscard]] uint64_t pattern_word(uint64_t pid, size_t index) {
    return (pid << 32) | index;
}

[[nodiscard]] bool pattern_intact(uint64_t pid) {
    for (size_t i = 0; i < kPatternWords; ++i) {
        if (g_pattern[i] != pattern_word(pid, i)) {
            return false;
        }
    }
    return true;
}

// Yields until kRoundMs have passed, so that the other copies run.
void let_others_run() {
    const uint64_t until = ulib::uptime_ms() + kRoundMs;
    while (ulib::uptime_ms() < until) {
        ulib::yield();
    }
}

}  // namespace

int main() {
    const ulib::ProcessId pid = ulib::getpid();
    ulib::require(g_owner == 0 && g_rounds_done == 0xFFFFFFFF,
                  "the globals start as the file says, in every copy");
    g_owner = pid;
    g_rounds_done = 0;
    for (size_t i = 0; i < kPatternWords; ++i) {
        g_pattern[i] = pattern_word(pid, i);
    }
    ulib::println("procdemo %u: started; my globals are at %p and %p, the same addresses in "
                  "every copy, and now hold my PID",
                  pid, &g_owner, static_cast<const void*>(g_pattern));

    for (uint32_t round = 1; round <= kRounds; ++round) {
        let_others_run();
        if (g_owner != pid || !pattern_intact(pid)) {
            ulib::println("procdemo %u: round %u: my globals changed (owner %u)", pid, round,
                          g_owner);
            return 1;
        }
        g_rounds_done = round;
        ulib::println("procdemo %u: round %u of %u: my globals are still mine (uptime %u ms)",
                      pid, round, kRounds, ulib::uptime_ms());
    }
    ulib::println("procdemo %u: %u rounds done; exit(%u)", pid, g_rounds_done, pid);
    ulib::exit(static_cast<int32_t>(pid));
}
