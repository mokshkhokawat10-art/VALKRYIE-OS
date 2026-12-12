// The shell's system commands (ROADMAP 5.3, 5.6, 5.7): information about the
// machine and the kernel, and its control. System service API only.

#include <stddef.h>
#include <stdint.h>

#include "commands.hpp"
#include "lib/string_view.hpp"
#include "sys/sys.hpp"

namespace valk::shell {

namespace {

constexpr lib::StringView kWeekdays[7] = {"Sunday",   "Monday", "Tuesday", "Wednesday",
                                          "Thursday", "Friday", "Saturday"};

struct FeatureName {
    uint32_t m_flag;
    lib::StringView m_name;
};

constexpr FeatureName kFeatureNames[] = {
    {sys::kCpuFpu, "fpu"},       {sys::kCpuTsc, "tsc"},         {sys::kCpuPae, "pae"},
    {sys::kCpuApic, "apic"},     {sys::kCpuSse, "sse"},         {sys::kCpuSse2, "sse2"},
    {sys::kCpuSse3, "sse3"},     {sys::kCpuX2Apic, "x2apic"},   {sys::kCpuRdrand, "rdrand"},
    {sys::kCpuNx, "nx"},         {sys::kCpuPage1G, "pdpe1gb"},  {sys::kCpuLongMode, "lm"},
    {sys::kCpuHypervisor, "hypervisor"},
};

[[nodiscard]] uint64_t kib(uint64_t bytes) {
    return bytes >> 10;
}

}  // namespace

void run_clear(const Arguments& /*args*/) {
    sys::clear_screen();
}

void run_echo(const Arguments& args) {
    for (size_t i = 1; i < args.size(); ++i) {
        sys::write(args[i]);
        if (i + 1 < args.size()) {
            sys::write(" ");
        }
    }
    sys::write("\n");
}

void run_version(const Arguments& /*args*/) {
    sys::VersionInfo info;
    if (const sys::Status status = sys::version(info); status != sys::Status::kOk) {
        report("version", "kernel", status);
        return;
    }
    sys::print("%s %s (%s)\nbuilt %s with %s\nbooted through %s firmware\n",
               lib::StringView{info.m_name}, lib::StringView{info.m_version},
               lib::StringView{info.m_architecture}, lib::StringView{info.m_build_date},
               lib::StringView{info.m_compiler}, lib::StringView{info.m_firmware});
}

void run_meminfo(const Arguments& /*args*/) {
    sys::MemoryInfo info;
    if (const sys::Status status = sys::memory_info(info); status != sys::Status::kOk) {
        report("meminfo", "memory", status);
        return;
    }
    const uint64_t used = info.m_managed_bytes - info.m_free_bytes;
    sys::print("Physical memory (frames of %u KiB)\n", kib(info.m_page_size));
    sys::print("  available  %8u KiB  reported by the boot loader\n", kib(info.m_available_bytes));
    sys::print("  managed    %8u KiB\n", kib(info.m_managed_bytes));
    sys::print("  used       %8u KiB\n", kib(used));
    sys::print("  free       %8u KiB\n", kib(info.m_free_bytes));
    if (info.m_ignored_bytes != 0) {
        sys::print("  not used   %8u KiB  above 4 GiB\n", kib(info.m_ignored_bytes));
    }
    sys::print("Kernel heap\n");
    sys::print("  mapped     %8u KiB\n", kib(info.m_heap_mapped_bytes));
    sys::print("  in use     %8u KiB  in %u blocks\n", kib(info.m_heap_used_bytes),
               info.m_heap_allocations);
    sys::print("  refused    %8u allocations\n", info.m_heap_failures);
}

void run_uptime(const Arguments& /*args*/) {
    sys::TimeInfo info;
    if (const sys::Status status = sys::time_info(info); status != sys::Status::kOk) {
        report("uptime", "timer", status);
        return;
    }
    const uint64_t total_seconds = info.m_uptime_ms / 1000;
    const uint64_t days = total_seconds / 86'400;
    const uint64_t hours = total_seconds / 3'600 % 24;
    const uint64_t minutes = total_seconds / 60 % 60;
    const uint64_t seconds = total_seconds % 60;
    const uint64_t hundredths = info.m_uptime_ms % 1000 / 10;
    sys::print("up ");
    if (days != 0) {
        sys::print("%u day%s, ", days, days == 1 ? "" : "s");
    }
    sys::print("%u:%02u:%02u.%02u (%u ticks at %u.%03u Hz)\n", hours, minutes, seconds,
               hundredths, info.m_ticks, info.m_tick_millihz / 1000, info.m_tick_millihz % 1000);
}

void run_date(const Arguments& /*args*/) {
    sys::DateTime now;
    if (const sys::Status status = sys::date_time(now); status != sys::Status::kOk) {
        report("date", "real-time clock", status);
        return;
    }
    const lib::StringView weekday = now.m_weekday < 7 ? kWeekdays[now.m_weekday] : "?";
    sys::print("%s %u-%02u-%02u %02u:%02u:%02u (RTC time, usually UTC)\n", weekday, now.m_year,
               now.m_month, now.m_day, now.m_hour, now.m_minute, now.m_second);
}

void run_cpuinfo(const Arguments& /*args*/) {
    sys::CpuInfo info;
    if (const sys::Status status = sys::cpu_info(info); status != sys::Status::kOk) {
        report("cpuinfo", "processor", status);
        return;
    }
    sys::print("vendor    %s\n", lib::StringView{info.m_vendor});
    if (info.m_brand[0] != '\0') {
        sys::print("model     %s\n", lib::StringView{info.m_brand});
    }
    sys::print("family    %u, model %u, stepping %u\n", info.m_family, info.m_model,
               info.m_stepping);
    sys::print("features ");
    for (const FeatureName& feature : kFeatureNames) {
        if ((info.m_features & feature.m_flag) != 0) {
            sys::print(" %s", feature.m_name);
        }
    }
    sys::print("\n");
}

void run_ps(const Arguments& /*args*/) {
    sys::print("   ID  STATE     CPU TICKS  STACK     NAME\n");
    sys::ThreadInfo info;
    const sys::ThreadId self = sys::current_thread();
    for (size_t i = 0; sys::thread_info(i, info) == sys::Status::kOk; ++i) {
        sys::print("%5u  %-8s  %9u  %3u KiB  %s%s\n", info.m_id,
                   sys::thread_state_name(info.m_state), info.m_cpu_ticks,
                   kib(info.m_stack_bytes), lib::StringView{info.m_name},
                   info.m_id == self ? " (this shell)" : "");
    }
}

void run_sleep(const Arguments& args) {
    uint64_t ms = 0;
    if (args.size() != 2 || !parse_unsigned(args[1], ms)) {
        report("sleep", "usage: sleep <milliseconds>");
        return;
    }
    sys::sleep_ms(ms);
}

void run_programs(const Arguments& /*args*/) {
    const bool desktop = sys::gui::available();
    sys::ProgramInfo info;
    size_t count = 0;
    for (size_t i = 0; sys::program_info(i, info) == sys::Status::kOk; ++i, ++count) {
        sys::print("  %-10s %s%s\n", lib::StringView{info.m_name},
                   lib::StringView{info.m_description},
                   info.m_graphical && !desktop ? " (needs the desktop)" : "");
    }
    if (count == 0) {
        sys::print("No programs.\n");
    }
}

void run_run(const Arguments& args) {
    if (args.size() != 2) {
        report("run", "usage: run <program> (see programs)");
        return;
    }
    sys::ThreadId id = 0;
    if (const sys::Status status = sys::start_program(args[1], id); status != sys::Status::kOk) {
        if (status == sys::Status::kUnsupported) {
            report("run", "this program needs the graphical desktop");
        } else {
            report("run", args[1], status);
        }
        return;
    }
    sys::print("%s started as thread %u\n", args[1], id);
}

void run_reboot(const Arguments& /*args*/) {
    sys::print("Restarting...\n");
    sys::reboot();
}

void run_shutdown(const Arguments& /*args*/) {
    sys::print("Powering off...\n");
    sys::shutdown();
}

}  // namespace valk::shell
