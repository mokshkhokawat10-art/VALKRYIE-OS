// The ELF loader's demonstration runner (ROADMAP 8.6, exec/demos.hpp). The
// programs are userspace/programs/*.cpp, linked by linker/user_elf.ld against
// the user-space library and put into the initrd's /bin by the Makefile.

#include "exec/demos.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/log.hpp"
#include "exec/elf.hpp"
#include "exec/loader.hpp"
#include "fs/node.hpp"
#include "fs/vfs.hpp"
#include "interrupts/vectors.hpp"
#include "lib/bytes.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "memory/heap.hpp"
#include "memory/pmm.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"
#include "syscall/syscall.hpp"
#include "time/timer.hpp"

namespace valk::exec {

namespace {

// The exit code the runner gives a program it terminates for running too long.
constexpr int32_t kTimedOutExitCode = -100;
// How often the runner looks whether a program has ended.
constexpr uint64_t kPollMs = 10;

constexpr lib::StringView kBinDirectory = "/bin";
constexpr lib::StringView kHelloPath = "/bin/hello";

// ---- Memory accounting ---------------------------------------------------------

struct MemorySnapshot {
    uint64_t m_free_frames = 0;
    uint64_t m_heap_mapped = 0;
    uint64_t m_heap_blocks = 0;
};

MemorySnapshot snapshot() {
    MemorySnapshot result;
    result.m_free_frames = pmm::stats().m_free_frames;
    const heap::Stats heap_stats = heap::stats();
    result.m_heap_mapped = heap_stats.m_mapped_bytes;
    result.m_heap_blocks = heap_stats.m_allocations;
    return result;
}

// Logs the change from `before` to `after`; true if nothing stayed behind:
// every frame that went is a page the heap grew by (the heap keeps its pages),
// and the heap holds as many blocks as before.
bool report_memory(lib::StringView what, const MemorySnapshot& before,
                   const MemorySnapshot& after) {
    const int64_t frames_taken =
        static_cast<int64_t>(before.m_free_frames) - static_cast<int64_t>(after.m_free_frames);
    const int64_t heap_growth = (static_cast<int64_t>(after.m_heap_mapped) -
                                 static_cast<int64_t>(before.m_heap_mapped)) /
                                static_cast<int64_t>(elf::kPageSize);
    const int64_t blocks = static_cast<int64_t>(after.m_heap_blocks) -
                           static_cast<int64_t>(before.m_heap_blocks);
    const bool clean = frames_taken == heap_growth && blocks == 0;
    if (clean) {
        log::info("elf-demo: memory after %s: %u free frames before and %u after (heap grew by "
                  "%d pages), %u heap blocks before and after: nothing left behind",
                  what, before.m_free_frames, after.m_free_frames, heap_growth,
                  after.m_heap_blocks);
    } else {
        log::warn("elf-demo: memory after %s: %u free frames before, %u after (heap grew by %d "
                  "pages), heap blocks %u -> %u: %d frames and %d blocks unaccounted for",
                  what, before.m_free_frames, after.m_free_frames, heap_growth,
                  before.m_heap_blocks, after.m_heap_blocks, frames_taken - heap_growth, blocks);
    }
    return clean;
}

// ---- /bin ----------------------------------------------------------------------

void list_directory(lib::StringView path) {
    fs::Node* directory = nullptr;
    {
        const arch::InterruptGuard guard;  // the VFS is not synchronized
        if (fs::lookup(path, directory) != fs::Status::kOk ||
            directory->type() != fs::NodeType::kDirectory) {
            directory = nullptr;
        }
    }
    if (directory == nullptr) {
        log::warn("elf-demo: no directory %s in the file system", path);
        return;
    }
    for (size_t index = 0;; ++index) {
        char name[64] = {};
        size_t name_size = 0;
        uint64_t size = 0;
        bool file = false;
        {
            const arch::InterruptGuard guard;
            fs::Node* child = nullptr;
            if (directory->child_at(index, child) != fs::Status::kOk) {
                break;
            }
            const lib::StringView child_name = child->name();
            name_size = child_name.size() < sizeof(name) - 1 ? child_name.size() : sizeof(name) - 1;
            for (size_t i = 0; i < name_size; ++i) {
                name[i] = child_name[i];
            }
            size = child->size();
            file = child->type() == fs::NodeType::kFile;
        }
        log::info("elf-demo:   %s/%s, %s, %u bytes", path, lib::StringView{name, name_size},
                  file ? "file" : "directory", size);
    }
}

// ---- What the loader must refuse ---------------------------------------------------

struct PathCase {
    lib::StringView m_path;
    lib::StringView m_what;
    Status m_expected;
    elf::Status m_elf_expected;  // with Status::kBadExecutable
};

constexpr PathCase kPathCases[] = {
    {"/bin/nosuchprogram", "a file that does not exist", Status::kFileNotFound, elf::Status::kOk},
    {"bin/hello", "a relative path", Status::kFileNotFound, elf::Status::kOk},
    {"/bin", "a directory", Status::kNotAFile, elf::Status::kOk},
    {"/etc/motd", "a text file", Status::kBadExecutable, elf::Status::kNotElf},
};

// One field of a copy of /bin/hello, damaged.
enum class Damage : uint8_t {
    kClass32,
    kBigEndian,
    kMachine,
    kSharedObject,
    kTruncated,
    kTableOutside,
    kKernelAddress,
    kNullAddress,
    kStackGuardAddress,
    kWritableCode,
    kFileSizeAboveMemSize,
    kOffsetOutside,
    kAlignment,
    kOverlap,
    kTooLarge,
    kEntryInData,
    kInterpreter,
    kTls,
    kExecutableStack,
};

struct DamageCase {
    Damage m_damage;
    lib::StringView m_what;
    elf::Status m_expected;
};

constexpr DamageCase kDamageCases[] = {
    {Damage::kClass32, "EI_CLASS = ELFCLASS32", elf::Status::kNot64Bit},
    {Damage::kBigEndian, "EI_DATA = ELFDATA2MSB", elf::Status::kNotLittleEndian},
    {Damage::kMachine, "e_machine = EM_386", elf::Status::kWrongMachine},
    {Damage::kSharedObject, "e_type = ET_DYN", elf::Status::kNotExecutable},
    {Damage::kTruncated, "the file cut inside its program headers",
     elf::Status::kBadProgramHeaders},
    {Damage::kTableOutside, "e_phoff near the end of the file", elf::Status::kBadProgramHeaders},
    {Damage::kKernelAddress, "code segment in the kernel half", elf::Status::kBadAddress},
    {Damage::kNullAddress, "code segment in the null page", elf::Status::kBadAddress},
    {Damage::kStackGuardAddress, "code segment in the stack's guard", elf::Status::kBadAddress},
    {Damage::kWritableCode, "code segment writable and executable",
     elf::Status::kWritableExecutable},
    {Damage::kFileSizeAboveMemSize, "p_filesz > p_memsz", elf::Status::kBadSegmentSize},
    {Damage::kOffsetOutside, "p_offset past the end of the file", elf::Status::kBadSegmentSize},
    {Damage::kAlignment, "p_align = 0x1800", elf::Status::kBadAlignment},
    {Damage::kOverlap, "second segment on the code's page", elf::Status::kOverlap},
    {Damage::kTooLarge, "p_memsz = 1 TiB", elf::Status::kImageTooLarge},
    {Damage::kEntryInData, "e_entry in the read-only data", elf::Status::kBadEntry},
    {Damage::kInterpreter, "a PT_INTERP segment", elf::Status::kDynamic},
    {Damage::kTls, "a PT_TLS segment", elf::Status::kUnsupportedSegment},
    {Damage::kExecutableStack, "PT_GNU_STACK with PF_X", elf::Status::kExecutableStack},
};

void write_le(lib::Span<uint8_t> bytes, size_t offset, uint64_t value, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        bytes[offset + i] = static_cast<uint8_t>(value >> (8 * i));
    }
}

// Where the program headers of a good file are: the first two PT_LOAD
// entries and PT_GNU_STACK, as file offsets of their entries.
struct Layout {
    size_t m_size = 0;
    size_t m_first_load = 0;
    size_t m_second_load = 0;
    size_t m_gnu_stack = 0;
    bool m_complete = false;
};

Layout find_layout(lib::Span<const uint8_t> file) {
    Layout layout;
    layout.m_size = file.size();
    const size_t table = static_cast<size_t>(elf::detail::read_u64(file, elf::kOffPhoff));
    const size_t count = elf::detail::read_u16(file, elf::kOffPhnum);
    size_t loads = 0;
    bool stack = false;
    for (size_t i = 0; i < count; ++i) {
        const size_t entry = table + i * elf::kProgramHeaderSize;
        const uint32_t type = elf::detail::read_u32(file, entry + elf::kOffPType);
        if (type == elf::kSegmentLoad && loads < 2) {
            (loads == 0 ? layout.m_first_load : layout.m_second_load) = entry;
            ++loads;
        } else if (type == elf::kSegmentGnuStack) {
            layout.m_gnu_stack = entry;
            stack = true;
        }
    }
    layout.m_complete = loads == 2 && stack;
    return layout;
}

// Damages `bytes`, a copy of the good file, as `damage` says; the size to
// load, which only kTruncated changes.
size_t apply(Damage damage, const Layout& layout, lib::Span<uint8_t> bytes) {
    const lib::Span<const uint8_t> view{bytes.data(), bytes.size()};
    const size_t load = layout.m_first_load;
    const uint64_t vaddr = elf::detail::read_u64(view, load + elf::kOffPVaddr);
    const uint64_t in_page = vaddr & (elf::kPageSize - 1);  // keeps the alignment rule
    switch (damage) {
    case Damage::kClass32:
        bytes[elf::kIdentClass] = 1;
        break;
    case Damage::kBigEndian:
        bytes[elf::kIdentData] = 2;
        break;
    case Damage::kMachine:
        write_le(bytes, elf::kOffMachine, 3, 2);
        break;
    case Damage::kSharedObject:
        write_le(bytes, elf::kOffType, elf::kTypeShared, 2);
        break;
    case Damage::kTruncated:
        return static_cast<size_t>(elf::detail::read_u64(view, elf::kOffPhoff)) + 20;
    case Damage::kTableOutside:
        write_le(bytes, elf::kOffPhoff, layout.m_size - 8, 8);
        break;
    case Damage::kKernelAddress:
        write_le(bytes, load + elf::kOffPVaddr, 0xFFFF'8000'0000'0000 | in_page, 8);
        break;
    case Damage::kNullAddress:
        write_le(bytes, load + elf::kOffPVaddr, in_page, 8);
        break;
    case Damage::kStackGuardAddress:
        write_le(bytes, load + elf::kOffPVaddr, (kStackBottom - elf::kPageSize) | in_page, 8);
        break;
    case Damage::kWritableCode:
        write_le(bytes, load + elf::kOffPFlags,
                 elf::kFlagRead | elf::kFlagWrite | elf::kFlagExecute, 4);
        break;
    case Damage::kFileSizeAboveMemSize:
        write_le(bytes, load + elf::kOffPFilesz,
                 elf::detail::read_u64(view, load + elf::kOffPMemsz) + 1, 8);
        break;
    case Damage::kOffsetOutside:
        write_le(bytes, load + elf::kOffPOffset, layout.m_size, 8);
        break;
    case Damage::kAlignment:
        write_le(bytes, load + elf::kOffPAlign, 0x1800, 8);
        break;
    case Damage::kOverlap: {
        const size_t second = layout.m_second_load;
        const uint64_t second_vaddr = elf::detail::read_u64(view, second + elf::kOffPVaddr);
        write_le(bytes, second + elf::kOffPVaddr,
                 (vaddr & ~(elf::kPageSize - 1)) | (second_vaddr & (elf::kPageSize - 1)), 8);
        break;
    }
    case Damage::kTooLarge:
        write_le(bytes, load + elf::kOffPMemsz, uint64_t{1} << 40, 8);
        break;
    case Damage::kEntryInData:
        write_le(bytes, elf::kOffEntry,
                 elf::detail::read_u64(view, layout.m_second_load + elf::kOffPVaddr), 8);
        break;
    case Damage::kInterpreter:
        write_le(bytes, load + elf::kOffPType, elf::kSegmentInterp, 4);
        break;
    case Damage::kTls:
        write_le(bytes, load + elf::kOffPType, elf::kSegmentTls, 4);
        break;
    case Damage::kExecutableStack:
        write_le(bytes, layout.m_gnu_stack + elf::kOffPFlags,
                 elf::kFlagRead | elf::kFlagWrite | elf::kFlagExecute, 4);
        break;
    }
    return layout.m_size;
}

// Has the loader refuse every case; the number refused as expected.
size_t run_refusals(size_t& cases) {
    size_t passed = 0;
    for (const PathCase& test : kPathCases) {
        ++cases;
        LoadInfo info;
        proc::ProcessId pid = 0;
        sched::ThreadId thread = 0;
        const Status status = spawn_elf(test.m_path, pid, thread, {}, &info);
        const bool elf_ok =
            status != Status::kBadExecutable || info.m_elf_status == test.m_elf_expected;
        if (status == test.m_expected && elf_ok) {
            ++passed;
            if (status == Status::kBadExecutable) {
                log::info("elf-demo: refused \"%s\" (%s): %s: %s, as expected", test.m_path,
                          test.m_what, status_name(status), elf::status_name(info.m_elf_status));
            } else if (status == Status::kFileNotFound) {
                log::info("elf-demo: refused \"%s\" (%s): %s (%s), as expected", test.m_path,
                          test.m_what, status_name(status), fs::status_name(info.m_fs_status));
            } else {
                log::info("elf-demo: refused \"%s\" (%s): %s, as expected", test.m_path,
                          test.m_what, status_name(status));
            }
        } else {
            log::warn("elf-demo: \"%s\" (%s): %s (%s); expected: %s", test.m_path, test.m_what,
                      status_name(status), elf::status_name(info.m_elf_status),
                      status_name(test.m_expected));
        }
    }

    // Two copies of the good file: one to keep, one to damage.
    FileImage good;
    FileImage work;
    if (read_file(kHelloPath, good) != Status::kOk || read_file(kHelloPath, work) != Status::kOk ||
        good.bytes().size() < elf::kHeaderSize) {
        log::warn("elf-demo: %s cannot be read: no damaged copies", kHelloPath);
        cases += sizeof(kDamageCases) / sizeof(kDamageCases[0]);
        return passed;
    }
    elf::Image image;
    if (inspect(good.bytes(), image) != Status::kOk) {
        log::warn("elf-demo: %s itself is refused: no damaged copies", kHelloPath);
        cases += sizeof(kDamageCases) / sizeof(kDamageCases[0]);
        return passed;
    }
    const Layout layout = find_layout(good.bytes());
    if (!layout.m_complete) {
        log::warn("elf-demo: %s lacks two PT_LOAD segments or PT_GNU_STACK", kHelloPath);
        cases += sizeof(kDamageCases) / sizeof(kDamageCases[0]);
        return passed;
    }
    for (const DamageCase& test : kDamageCases) {
        ++cases;
        lib::copy_bytes_forward(work.writable_bytes().data(), good.bytes().data(),
                                good.bytes().size());
        const size_t size = apply(test.m_damage, layout, work.writable_bytes());
        LoadInfo info;
        proc::ProcessId pid = 0;
        sched::ThreadId thread = 0;
        const Status status = spawn_elf_image(
            "damaged", lib::Span<const uint8_t>{work.bytes().data(), size}, pid, thread, {},
            &info);
        if (status == Status::kBadExecutable && info.m_elf_status == test.m_expected) {
            ++passed;
            log::info("elf-demo: refused %s with %s: %s, as expected", kHelloPath, test.m_what,
                      elf::status_name(info.m_elf_status));
        } else {
            log::warn("elf-demo: %s with %s: %s (%s); expected: %s", kHelloPath, test.m_what,
                      status_name(status), elf::status_name(info.m_elf_status),
                      elf::status_name(test.m_expected));
            if (status == Status::kOk) {
                static_cast<void>(proc::terminate(pid, kTimedOutExitCode));
            }
        }
    }
    return passed;
}

// ---- Running programs ------------------------------------------------------------

enum class Expect : uint8_t {
    kExitCode,  // exit() or a return from main() with m_value
    kOwnPid,    // the same with its own PID
    kFault,     // ended by exception m_value
};

struct ProgramRun {
    lib::StringView m_path;
    lib::StringView m_shows;
    Expect m_expect;
    int32_t m_value;
};

constexpr ProgramRun kHello{"/bin/hello", "welcome message and its PID", Expect::kExitCode, 0};
constexpr ProgramRun kSysinfo{"/bin/sysinfo", "uptime, process information, data and .bss",
                              Expect::kExitCode, 0};
constexpr ProgramRun kProcdemo{"/bin/procdemo", "one of three independent processes at once",
                               Expect::kOwnPid, 0};
constexpr ProgramRun kPerms{"/bin/perms", "page permissions: writes to its read-only data",
                            Expect::kFault, intr::kPageFault};
constexpr size_t kProcdemoCount = 3;

void flags_text(const elf::Segment& segment, char (&out)[4]) {
    out[0] = (segment.m_flags & elf::kFlagRead) != 0 ? 'r' : '-';
    out[1] = segment.writable() ? 'w' : '-';
    out[2] = segment.executable() ? 'x' : '-';
    out[3] = '\0';
}

// Starts `run` and logs what was loaded, with interrupts off, so that the
// program cannot print before these lines are complete.
bool start(const ProgramRun& run, proc::ProcessId& pid) {
    proc::SpawnOptions options;
    options.m_parent_collects = true;  // the runner collects it, exit status and all
    sched::ThreadId thread = 0;
    LoadInfo info;
    const arch::InterruptGuard guard;
    const Status status = spawn_elf(run.m_path, pid, thread, options, &info);
    if (status != Status::kOk) {
        log::warn("elf-demo: \"%s\" not started: %s (file: %s, ELF: %s, process: %s)",
                  run.m_path, status_name(status), fs::status_name(info.m_fs_status),
                  elf::status_name(info.m_elf_status), proc::status_name(info.m_proc_status));
        return false;
    }
    log::info("elf-demo: \"%s\" (%s): process %u, thread %u; %u-byte ELF64 file, entry "
              "0x%016X",
              run.m_path, run.m_shows, pid, thread, info.m_file_size, info.m_entry);
    for (size_t i = 0; i < info.m_segment_count; ++i) {
        const elf::Segment& segment = info.m_segments[i];
        char flags[4];
        flags_text(segment, flags);
        log::info("elf-demo:   segment %u: 0x%016X-0x%016X %s, %u bytes from the file, %u "
                  "zero-filled",
                  i + 1, segment.page_start(), segment.page_end(), flags, segment.m_filesz,
                  segment.m_memsz - segment.m_filesz);
    }
    log::info("elf-demo:   stack: 0x%016X-0x%016X rw-, %u KiB unmapped guard below; RSP "
              "0x%016X at argc",
              kStackBottom, kStackTop, kStackGuardSize / 1024, info.m_initial_rsp);
    return true;
}

// Logs how `run` (process `pid`) ended; true if as it is meant to.
bool judge(const ProgramRun& run, proc::ProcessId pid, const proc::ExitInfo& info) {
    const uint64_t run_ms = timer::ticks_to_ms(info.m_exit_tick - info.m_created_tick);
    bool as_expected = false;
    switch (run.m_expect) {
    case Expect::kExitCode:
        as_expected = info.m_reason == proc::ExitReason::kExited && info.m_exit_code == run.m_value;
        break;
    case Expect::kOwnPid:
        as_expected = info.m_reason == proc::ExitReason::kExited &&
                      info.m_exit_code == static_cast<int32_t>(pid);
        break;
    case Expect::kFault:
        as_expected = info.m_reason == proc::ExitReason::kFaulted &&
                      info.m_fault.m_vector == run.m_value &&
                      info.m_exit_code ==
                          proc::fault_exit_code(static_cast<uint8_t>(run.m_value));
        break;
    }
    const lib::StringView verdict = as_expected ? lib::StringView{"as expected"}
                                                : lib::StringView{"NOT as expected"};
    if (info.m_reason == proc::ExitReason::kFaulted) {
        log::info("elf-demo: \"%s\" (process %u) faulted: %s at RIP 0x%016X, address 0x%016X; "
                  "exit code %d, %s; ran %u ms",
                  run.m_path, pid, intr::exception_name(info.m_fault.m_vector),
                  info.m_fault.m_rip, info.m_fault.m_address, info.m_exit_code, verdict, run_ms);
    } else {
        log::info("elf-demo: \"%s\" (process %u) %s with code %d, %s; ran %u ms", run.m_path, pid,
                  proc::exit_reason_name(info.m_reason), info.m_exit_code, verdict, run_ms);
    }
    return as_expected;
}

// Waits for process `pid` until `deadline` (uptime ms); terminates it then.
bool finish(const ProgramRun& run, proc::ProcessId pid, uint64_t deadline) {
    proc::ExitInfo info;
    for (;;) {
        const proc::Status status = proc::collect(pid, info);
        if (status == proc::Status::kOk) {
            return judge(run, pid, info);
        }
        if (status != proc::Status::kStillRunning) {
            log::warn("elf-demo: \"%s\" (process %u) cannot be collected: %s", run.m_path, pid,
                      proc::status_name(status));
            return false;
        }
        if (timer::uptime_ms() >= deadline) {
            break;
        }
        sched::sleep_ms(kPollMs);
    }
    log::warn("elf-demo: \"%s\" (process %u) still runs after %u ms: terminated", run.m_path, pid,
              kDemoTimeoutMs);
    if (proc::terminate(pid, kTimedOutExitCode) == proc::Status::kOk &&
        proc::wait(pid, info) == proc::Status::kOk) {
        static_cast<void>(judge(run, pid, info));
    }
    return false;
}

bool run_alone(const ProgramRun& run) {
    proc::ProcessId pid = 0;
    if (!start(run, pid)) {
        return false;
    }
    return finish(run, pid, timer::uptime_ms() + kDemoTimeoutMs);
}

// kProcdemoCount processes of the same program at once.
size_t run_together(const ProgramRun& run, size_t& cases) {
    proc::ProcessId pids[kProcdemoCount] = {};
    bool started[kProcdemoCount] = {};
    for (size_t i = 0; i < kProcdemoCount; ++i) {
        started[i] = start(run, pids[i]);
    }
    const uint64_t deadline = timer::uptime_ms() + kDemoTimeoutMs;
    size_t passed = 0;
    for (size_t i = 0; i < kProcdemoCount; ++i) {
        ++cases;
        if (started[i] && finish(run, pids[i], deadline)) {
            ++passed;
        }
    }
    return passed;
}

// The "elf-demo" process's thread.
void run_demos(void*) {
    log::info("elf-demo: ELF loader demonstration (process %u); executables in %s:",
              proc::current_pid(), kBinDirectory);
    list_directory(kBinDirectory);
    size_t cases = 0;
    size_t passed = 0;

    // Refusals, each before anything is mapped; the file buffers go too.
    const MemorySnapshot before_refusals = snapshot();
    passed += run_refusals(cases);
    ++cases;
    if (report_memory("the refused loads", before_refusals, snapshot())) {
        ++passed;
    }

    const syscall::Stats calls_before = syscall::stats();
    const proc::Stats processes_before = proc::stats();
    const MemorySnapshot before_runs = snapshot();
    cases += 2;
    passed += run_alone(kHello) ? 1 : 0;
    passed += run_alone(kSysinfo) ? 1 : 0;
    passed += run_together(kProcdemo, cases);
    ++cases;
    passed += run_alone(kPerms) ? 1 : 0;
    const proc::Stats processes_after = proc::stats();
    ++cases;
    if (report_memory("the ELF processes ended", before_runs, snapshot())) {
        ++passed;
    }
    const syscall::Stats calls_after = syscall::stats();
    log::info("elf-demo: processes: %u created and %u freed meanwhile; %u in the table now",
              processes_after.m_created - processes_before.m_created,
              processes_after.m_released - processes_before.m_released,
              processes_after.m_processes);
    log::info("elf-demo: system calls meanwhile: %u, %u through SYSCALL; refused: %u unknown "
              "numbers, %u bad addresses, %u other errors",
              calls_after.m_calls - calls_before.m_calls,
              calls_after.m_syscall_entries - calls_before.m_syscall_entries,
              calls_after.m_no_such_call - calls_before.m_no_such_call,
              calls_after.m_bad_address - calls_before.m_bad_address,
              calls_after.m_other_errors - calls_before.m_other_errors);
    if (passed == cases) {
        log::info("elf-demo: all %u checks passed", cases);
    } else {
        log::warn("elf-demo: %u of %u checks passed", passed, cases);
    }
}

}  // namespace

void start_demos() {
    proc::ProcessId pid = 0;
    sched::ThreadId thread = 0;
    if (const proc::Status status = proc::spawn("elf-demo", &run_demos, nullptr, pid, thread);
        status != proc::Status::kOk) {
        log::warn("elf-demo: not started: %s", proc::status_name(status));
        return;
    }
    log::info("elf-demo: process %u started (\"elfdemo\" on the command line)", pid);
}

}  // namespace valk::exec
