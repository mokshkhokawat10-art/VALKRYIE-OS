// The user-space file demonstration's runner (ROADMAP 9.6,
// syscall/file_demos.hpp). The programs are userspace/programs/files.cpp,
// fileshare.cpp and filewriter.cpp; the runner prepares the volumes, starts the
// programs, checks how they end and what they left, and cleans up, all through
// the file services.

#include "syscall/file_demos.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/log.hpp"
#include "exec/loader.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"
#include "sys/fs.hpp"
#include "time/timer.hpp"

namespace valk::syscall {

namespace {

constexpr lib::StringView kVolume = "/mnt/ata0p1";
constexpr lib::StringView kSecondVolume = "/mnt/ata0p2";
constexpr lib::StringView kSecondDevice = "ata0p2";
constexpr lib::StringView kReadOnlyFile = "/mnt/ata0p1/RDONLY.TXT";
constexpr lib::StringView kShared = "/mnt/ata0p1/SHARED.TXT";
constexpr lib::StringView kWriterFile = "/mnt/ata0p1/WRITER.BIN";

constexpr size_t kSharers = 3;
constexpr size_t kLinesEach = 20;   // userspace/programs/fileshare.cpp
constexpr size_t kLineLength = 15;  // "p00012 line 07\n"
constexpr int32_t kEndedByRunner = -9;
constexpr uint64_t kPollMs = 10;

struct Score {
    size_t m_checks = 0;
    size_t m_passed = 0;

    void check(bool ok, lib::StringView what) {
        ++m_checks;
        if (ok) {
            ++m_passed;
            log::info("file-demo: %s: yes", what);
        } else {
            log::warn("file-demo: %s: NO", what);
        }
    }
};

bool start(lib::StringView path, proc::ProcessId& pid) {
    proc::SpawnOptions options;
    options.m_parent_collects = true;
    sched::ThreadId thread = 0;
    if (const exec::Status status = exec::spawn_elf(path, pid, thread, options);
        status != exec::Status::kOk) {
        log::warn("file-demo: %s not started: %s", path, exec::status_name(status));
        return false;
    }
    log::info("file-demo: %s started as process %u", path, pid);
    return true;
}

// Waits for `pid`, at most kFileDemoTimeoutMs; true if it exited with code 0.
bool finish(proc::ProcessId pid) {
    proc::ExitInfo info;
    const uint64_t deadline = timer::uptime_ms() + kFileDemoTimeoutMs;
    proc::Status status = proc::collect(pid, info);
    while (status == proc::Status::kStillRunning && timer::uptime_ms() < deadline) {
        sched::sleep_ms(kPollMs);
        status = proc::collect(pid, info);
    }
    if (status == proc::Status::kStillRunning) {
        log::warn("file-demo: process %u still runs: terminated", pid);
        static_cast<void>(proc::terminate(pid, kEndedByRunner));
        status = proc::wait(pid, info);
    }
    if (status != proc::Status::kOk) {
        return false;
    }
    log::info("file-demo: process %u %s with code %d", pid, proc::exit_reason_name(info.m_reason),
              info.m_exit_code);
    return info.m_reason == proc::ExitReason::kExited && info.m_exit_code == 0;
}

[[nodiscard]] uint64_t free_bytes(lib::StringView path) {
    sys::MountInfo mount;
    for (size_t i = 0; sys::mount_info(i, mount) == sys::Status::kOk; ++i) {
        if (lib::StringView{mount.m_path} == path) {
            return mount.m_free_bytes;
        }
    }
    return 0;
}

// Whether the shared file is made of whole lines, kLinesEach of each of the
// processes, each one's in order.
bool shared_file_right(const proc::ProcessId (&pids)[kSharers]) {
    sys::Handle handle = 0;
    if (sys::open(kShared, sys::kOpenRead, handle) != sys::Status::kOk) {
        return false;
    }
    size_t next[kSharers] = {};
    size_t lines = 0;
    size_t switches = 0;
    size_t previous = kSharers;
    bool right = true;
    for (;;) {
        char line[kLineLength] = {};
        size_t count = 0;
        if (sys::read(handle, line, count) != sys::Status::kOk || count == 0) {
            break;
        }
        uint32_t pid = 0;
        for (size_t i = 1; i <= 5; ++i) {
            pid = pid * 10 + static_cast<uint32_t>(line[i] - '0');
        }
        const size_t number = static_cast<size_t>(line[12] - '0') * 10 +
                              static_cast<size_t>(line[13] - '0');
        size_t who = 0;
        while (who < kSharers && pids[who] != pid) {
            ++who;
        }
        if (count != kLineLength || line[0] != 'p' || line[kLineLength - 1] != '\n' ||
            who == kSharers || number != next[who]) {
            right = false;
            break;
        }
        ++next[who];
        ++lines;
        switches += who != previous ? 1 : 0;
        previous = who;
    }
    static_cast<void>(sys::close(handle));
    log::info("file-demo: %s: %u whole lines, the writer changing %u times", kShared, lines,
              switches);
    return right && lines == kSharers * kLinesEach;
}

// What the programs expect: a read-only file, and the second volume read-only.
bool prepare() {
    const sys::Status made = sys::create_file(kReadOnlyFile);
    if (made != sys::Status::kOk && made != sys::Status::kExists) {
        log::warn("file-demo: %s: %s", kReadOnlyFile, sys::status_name(made));
        return false;
    }
    if (sys::set_attributes(kReadOnlyFile, sys::kAttrReadOnly) != sys::Status::kOk) {
        return false;
    }
    return sys::unmount(kSecondVolume) == sys::Status::kOk &&
           sys::mount(kSecondDevice, kSecondVolume, sys::kMountReadOnly) == sys::Status::kOk;
}

void clean_up() {
    static_cast<void>(sys::set_attributes(kReadOnlyFile, 0));
    static_cast<void>(sys::remove(kReadOnlyFile));
    static_cast<void>(sys::unmount(kSecondVolume));
    static_cast<void>(sys::mount(kSecondDevice, kSecondVolume, 0));
}

void run_sharers(Score& score) {
    static_cast<void>(sys::remove(kShared));
    proc::ProcessId pids[kSharers] = {};
    bool started = true;
    for (proc::ProcessId& pid : pids) {
        started = start("/bin/fileshare", pid) && started;
    }
    sched::sleep_ms(200);
    const sys::Status busy = sys::remove(kShared);
    log::info("file-demo: removing %s while they have it open: %s", kShared,
              sys::status_name(busy));
    bool ended = started;
    for (const proc::ProcessId pid : pids) {
        ended = pid != 0 && finish(pid) && ended;
    }
    score.check(ended, "three processes used files at once and exited with 0");
    score.check(busy == sys::Status::kBusy, "a file another process has open cannot be removed");
    score.check(shared_file_right(pids), "the shared file holds every line of each, unbroken");
    const sys::Status removed = sys::remove(kShared);
    score.check(removed == sys::Status::kOk,
                "it can be removed once they have ended without closing it");
}

void run_writer(Score& score) {
    const uint64_t free_before = free_bytes(kVolume);
    constexpr uint64_t kRunMs[] = {150, 230, 310, 170, 290};
    size_t right = 0;
    size_t deferred = 0;
    for (const uint64_t run_ms : kRunMs) {
        proc::ProcessId pid = 0;
        if (!start("/bin/filewriter", pid)) {
            break;
        }
        sched::sleep_ms(run_ms);
        const uint64_t asked = timer::uptime_ms();
        // Its only thread ends at once, unless it is inside a file operation,
        // which it then completes first (fs::VfsGuard).
        bool inside = false;
        {
            const arch::InterruptGuard guard;
            static_cast<void>(proc::terminate(pid, kEndedByRunner));
            proc::ProcessInfo state;
            inside = proc::find(pid, state) && state.m_state != proc::ProcessState::kTerminated;
        }
        deferred += inside ? 1 : 0;
        proc::ExitInfo info;
        if (proc::wait(pid, info) != proc::Status::kOk) {
            break;
        }
        sys::FileStat left;
        const sys::Status there = sys::stat(kWriterFile, left);
        const sys::Status removed = sys::remove(kWriterFile);
        log::info("file-demo: process %u %s %s, gone within %u ms; its file: %u bytes; removed: %s",
                  pid, proc::exit_reason_name(info.m_reason),
                  inside ? "inside a file operation, which it finished" : "outside file operations",
                  timer::uptime_ms() - asked, left.m_size, sys::status_name(removed));
        if (info.m_reason == proc::ExitReason::kTerminated && there == sys::Status::kOk &&
            removed == sys::Status::kOk) {
            ++right;
        }
    }
    score.check(right == sizeof(kRunMs) / sizeof(kRunMs[0]),
                "a writer terminated five times left a file that could be removed");
    log::info("file-demo: %u of them were terminated inside a file operation", deferred);
    const uint64_t free_after = free_bytes(kVolume);
    log::info("file-demo: %s: %u bytes free before, %u after", kVolume, free_before, free_after);
    score.check(free_after == free_before, "the volume has the free space it had");
}

// The "file-demo" process's thread.
void run_file_demos(void*) {
    log::info("file-demo: ring-3 programs and the files of %s (process %u is their parent)",
              kVolume, proc::current_pid());
    if (free_bytes(kVolume) == 0 || !prepare()) {
        log::warn("file-demo: needs the FAT32 development disk (make run-fat-disk)");
        return;
    }
    Score score;
    proc::ProcessId pid = 0;
    score.check(start("/bin/files", pid) && finish(pid), "/bin/files did all it should");
    run_sharers(score);
    run_writer(score);
    clean_up();
    if (score.m_passed == score.m_checks) {
        log::info("file-demo: all %u checks passed", score.m_checks);
    } else {
        log::warn("file-demo: %u of %u checks passed", score.m_passed, score.m_checks);
    }
}

}  // namespace

void start_file_demos() {
    proc::ProcessId pid = 0;
    sched::ThreadId thread = 0;
    if (const proc::Status status =
            proc::spawn("file-demo", &run_file_demos, nullptr, pid, thread);
        status != proc::Status::kOk) {
        log::warn("file-demo: not started: %s", proc::status_name(status));
        return;
    }
    log::info("file-demo: process %u started (\"filedemo\" on the command line)", pid);
}

}  // namespace valk::syscall
