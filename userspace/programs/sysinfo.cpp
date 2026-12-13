// sysinfo (ROADMAP 8.6): system information from an ELF executable. Uptime,
// its process's record and its memory: the initialized data the loader copied
// from the file, the .bss it zero-filled (p_memsz above p_filesz), both
// writable, and its stack below the top of the user region.

#include "user/ulib.hpp"

using namespace valk;

namespace {

constexpr uint32_t kDataPattern = 0xC0FFEE11;
constexpr size_t kBssSize = 3 * 4096;

// .data: file-backed, writable.
constinit uint32_t g_data_word = kDataPattern;
// .bss: no file bytes, zero-filled by the loader, three pages.
constinit uint8_t g_bss_block[kBssSize] = {};

// The number of bytes of g_bss_block that are not zero.
[[nodiscard]] size_t nonzero_bytes() {
    size_t count = 0;
    for (size_t i = 0; i < kBssSize; ++i) {
        count += g_bss_block[i] != 0 ? 1 : 0;
    }
    return count;
}

}  // namespace

int main() {
    const uint64_t start = ulib::uptime_ms();
    ulib::println("sysinfo: VALKRYIE OS system information, uptime %u ms", start);

    const ulib::Result<ulib::ProcessInfo> self = ulib::self_info();
    ulib::require(self.ok(), "get_process_info(0) succeeds");
    const ulib::ProcessInfo& info = self.value();
    ulib::println("sysinfo: process %u \"%s\", parent %u, state %s, %u thread (%u in ring 3), "
                  "%u children",
                  info.m_pid, info.name(), info.m_parent, ulib::state_name(info.m_state),
                  info.m_threads, info.m_user_threads, info.m_children);
    ulib::println("sysinfo: created at %u ms of uptime, CPU time so far %u ms", info.m_start_time_ms,
                  info.m_cpu_time_ms);
    ulib::require(info.m_pid == ulib::getpid(), "its record is its own");
    ulib::require(info.name() == "sysinfo", "named after its file");
    ulib::require(info.m_user_threads == 1, "one thread, in ring 3");

    // Memory: what the loader put where.
    ulib::require(g_data_word == kDataPattern, ".data holds the value from the file");
    const size_t dirty = nonzero_bytes();
    ulib::require(dirty == 0, ".bss is zero");
    g_data_word = ~kDataPattern;
    for (size_t i = 0; i < kBssSize; ++i) {
        g_bss_block[i] = static_cast<uint8_t>(i + 1);
    }
    // Every byte changed but those where i + 1 is a multiple of 256 (wrapped to 0).
    ulib::require(g_data_word == ~kDataPattern && nonzero_bytes() == kBssSize - kBssSize / 256,
                  ".data and .bss are writable");
    uint64_t local = 0;
    ulib::println("sysinfo: .data at %p held 0x%X from the file; %u bytes of .bss at %p were all "
                  "zero; both writable",
                  &g_data_word, kDataPattern, kBssSize, static_cast<const void*>(g_bss_block));
    ulib::println("sysinfo: stack variable at %p, in the 64 KiB below 0x00007FFFFFFFE000",
                  &local);

    // Uptime while yielding.
    uint64_t now = start;
    uint64_t yields = 0;
    while (now < start + 50) {
        ulib::yield();
        ++yields;
        now = ulib::uptime_ms();
    }
    ulib::println("sysinfo: uptime %u ms after %u yield() calls; done", now, yields);
    return 0;
}
