#pragma once

// The ELF loader (ROADMAP 8.6, ARCHITECTURE.md §9): a static ELF64 executable
// from the file system, or from memory, becomes a ring-3 process of its own.
//
// spawn_elf(path) reads the file through the VFS into a kernel buffer and
// passes it to spawn_elf_image(), which:
//   1. checks the whole file and plans the load (exec/elf.hpp), before
//      anything is allocated;
//   2. creates an address space (vmm::AddressSpace::create());
//   3. maps each PT_LOAD segment's pages as new zeroed frames with the
//      segment's permissions (user; read only, read and write, or read and
//      execute; never write and execute; NX unless executable), and copies its
//      p_filesz file bytes in through the direct map; the rest up to p_memsz,
//      the .bss, stays zero;
//   4. maps the stack, kStackSize bytes below kStackTop, read and write, NX,
//      and writes the System V initial process stack at its top: argc,
//      argv (the path, then the program's arguments, ROADMAP 9.7.2), an empty
//      environment and an auxiliary vector;
//   5. starts the first thread in ring 3 at e_entry with RSP at argc
//      (proc::spawn_user(), which checks the context and its pages again).
// On any failure after step 2 the address space is destroyed, with every frame
// and table it holds; the file buffer is always freed. Nothing is left behind.
//
// The user half of an ELF process:
//
//   0x0000000000400000  kSegmentBase: segments from here (mm::kUserBase)
//         ...           up to kSegmentLimit
//   kSegmentLimit       kStackGuardSize of address space never mapped
//   kStackBottom        the stack, kStackSize, growing down
//   kStackTop           one unmapped page up to mm::kUserEnd
//
// Normal kernel code only, after user::init() and sched::init().

#include <stddef.h>
#include <stdint.h>

#include "exec/elf.hpp"
#include "fs/node.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "memory/layout.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"
#include "process/user_mode.hpp"

namespace valk::exec {

inline constexpr uint64_t kSegmentBase = mm::kUserBase;
inline constexpr uint64_t kStackTop = user::kStackTop;  // mm::kUserEnd - one page
inline constexpr uint64_t kStackSize = 64 * 1024;
inline constexpr uint64_t kStackBottom = kStackTop - kStackSize;
inline constexpr uint64_t kStackGuardSize = 1024 * 1024;
inline constexpr uint64_t kSegmentLimit = kStackBottom - kStackGuardSize;

// All segments of one executable together: 16 MiB.
inline constexpr uint64_t kMaxImagePages = 4096;
// The largest file spawn_elf() reads: 4 MiB.
inline constexpr uint64_t kMaxFileSize = 4 * 1024 * 1024;

// A program's argument list (ROADMAP 9.7.2): argv[0], the path, included; and
// the text of all of them together, each with its NUL. A fraction of the stack,
// on which they lie.
inline constexpr size_t kMaxArguments = 16;
inline constexpr size_t kMaxArgumentBytes = 2048;

static_assert(kStackBottom % elf::kPageSize == 0 && kSegmentLimit % elf::kPageSize == 0,
              "the ELF layout is in whole pages");
static_assert(kSegmentBase < kSegmentLimit, "room for segments");
static_assert(kMaxArgumentBytes * 8 <= kStackSize, "the arguments leave the stack to the program");

// The auxiliary vector's entry types the loader writes (System V gABI).
inline constexpr uint64_t kAuxNull = 0;    // AT_NULL: the end
inline constexpr uint64_t kAuxPageSize = 6;  // AT_PAGESZ
inline constexpr uint64_t kAuxEntry = 9;   // AT_ENTRY: the program's entry point

enum class Status : uint8_t {
    kOk,
    kFileNotFound,    // the VFS gave m_fs_status for the path (not found, invalid path, ...)
    kNotAFile,        // a directory
    kFileTooLarge,    // above kMaxFileSize
    kReadFailed,      // the VFS failed, or the file changed size, while it was read
    kBadExecutable,   // not an executable this loader takes: m_elf_status says why
    kBadArguments,    // more than kMaxArguments or kMaxArgumentBytes, or a NUL inside one
    kNoMemory,        // no memory for the file buffer, the address space, a segment or the stack
    kNotStarted,      // proc::spawn_user() refused: m_proc_status says why
};

[[nodiscard]] lib::StringView status_name(Status status);

// What a spawn did, for the caller's log; the details of a failure too.
struct LoadInfo {
    uint64_t m_file_size = 0;
    uint64_t m_entry = 0;
    uint64_t m_initial_rsp = 0;  // where argc is
    size_t m_segment_count = 0;
    elf::Segment m_segments[elf::kMaxLoadSegments];
    uint64_t m_segment_pages = 0;
    uint64_t m_stack_pages = 0;
    fs::Status m_fs_status = fs::Status::kOk;
    elf::Status m_elf_status = elf::Status::kOk;
    proc::Status m_proc_status = proc::Status::kOk;
};

// A file read whole into a kernel heap buffer, which it frees.
class FileImage {
public:
    constexpr FileImage() = default;
    FileImage(const FileImage&) = delete;
    FileImage& operator=(const FileImage&) = delete;
    ~FileImage();

    [[nodiscard]] lib::Span<const uint8_t> bytes() const { return {m_data, m_size}; }
    // The buffer itself: the caller's copy, to change as it likes.
    [[nodiscard]] lib::Span<uint8_t> writable_bytes() { return {m_data, m_size}; }

private:
    friend Status read_file(lib::StringView path, FileImage& out, LoadInfo* info);

    uint8_t* m_data = nullptr;
    size_t m_size = 0;
};

// Reads the file at `path`, a normalized absolute path, into `out`, which
// must be empty: kFileNotFound, kNotAFile, kFileTooLarge, kReadFailed or
// kNoMemory otherwise. The VFS is read in chunks, each with interrupts off.
[[nodiscard]] Status read_file(lib::StringView path, FileImage& out, LoadInfo* info = nullptr);

// The checks of spawn_elf_image() alone, nothing allocated: kOk or
// kBadExecutable, with the plan in `image`.
[[nodiscard]] Status inspect(lib::Span<const uint8_t> file, elf::Image& image);

// A new process running the executable at `path`, a normalized absolute path
// ("/bin/hello"), a child of the calling thread's process. Its name is the
// path's last component; argv[0] is the path, argv[1] onwards `arguments`, whose
// text is copied. `info`, if given, says what was loaded or why not.
[[nodiscard]] Status spawn_elf(lib::StringView path, lib::Span<const lib::StringView> arguments,
                               proc::ProcessId& pid, sched::ThreadId& thread,
                               const proc::SpawnOptions& options = {}, LoadInfo* info = nullptr);

// The same without arguments: argc is 1.
[[nodiscard]] Status spawn_elf(lib::StringView path, proc::ProcessId& pid,
                               sched::ThreadId& thread, const proc::SpawnOptions& options = {},
                               LoadInfo* info = nullptr);

// The same from an executable in memory, for a process called `name` with
// argv[0] `name`.
[[nodiscard]] Status spawn_elf_image(lib::StringView name, lib::Span<const uint8_t> file,
                                     proc::ProcessId& pid, sched::ThreadId& thread,
                                     const proc::SpawnOptions& options = {},
                                     LoadInfo* info = nullptr);

}  // namespace valk::exec
