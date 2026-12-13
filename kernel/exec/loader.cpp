// The ELF loader (ROADMAP 8.6, exec/loader.hpp).

#include "exec/loader.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "fs/vfs.hpp"
#include "memory/address.hpp"
#include "memory/address_space.hpp"
#include "memory/heap.hpp"
#include "memory/vmm.hpp"
#include "process/user_context.hpp"

namespace valk::exec {

namespace {

constexpr elf::Limits kLimits{kSegmentBase, kSegmentLimit, kMaxImagePages};

// How much of a file one VFS read copies, with interrupts off.
constexpr size_t kReadChunk = 4096;

// The page permissions of a segment: always user and readable; NX unless
// executable (elf::parse() refuses writable and executable together).
[[nodiscard]] constexpr uint32_t permissions_of(const elf::Segment& segment) {
    uint32_t permissions = vmm::kUser;
    if (segment.writable()) {
        permissions |= vmm::kWritable;
    }
    if (segment.executable()) {
        permissions |= vmm::kExecutable;
    }
    return permissions;
}

// The last component of a normalized path: "hello" for "/bin/hello".
[[nodiscard]] constexpr lib::StringView base_name(lib::StringView path) {
    size_t start = 0;
    for (size_t i = 0; i < path.size(); ++i) {
        if (path[i] == '/') {
            start = i + 1;
        }
    }
    return {path.data() + start, path.size() - start};
}

static_assert(base_name("/bin/hello") == "hello" && base_name("/hello") == "hello",
              "a process is named after its file");

// The System V initial process stack (x86-64 psABI §3.4.1), at the top of the
// stack, which is mapped and zeroed: from RSP up, argc, argv[0], the NULL that
// ends argv, the NULL that ends the (empty) environment, and the auxiliary
// vector; above it the argument string, and an 8-byte zero end marker just
// below kStackTop. RSP, at argc, is 16-byte aligned, as the psABI asks at
// process entry. False if the stack is not mapped (a bug).
[[nodiscard]] bool write_initial_stack(const vmm::AddressSpace& space, lib::StringView argument,
                                       uint64_t entry, uint64_t& rsp) {
    // The string with its NUL, which the zeroed page already holds.
    const uint64_t string_at =
        (kStackTop - sizeof(uint64_t) - (argument.size() + 1)) & ~(user::kStackAlignment - 1);
    const lib::Span<const uint8_t> string{reinterpret_cast<const uint8_t*>(argument.data()),
                                          argument.size()};
    const uint64_t words[] = {
        1,                       // argc
        string_at,               // argv[0]
        0,                       // the end of argv
        0,                       // the end of envp
        kAuxPageSize, elf::kPageSize,
        kAuxEntry, entry,
        kAuxNull, 0,
    };
    rsp = (string_at - sizeof(words)) & ~(user::kStackAlignment - 1);
    const lib::Span<const uint8_t> vector{reinterpret_cast<const uint8_t*>(words), sizeof(words)};
    return user::copy_into_space(space, string_at, string) &&
           user::copy_into_space(space, rsp, vector);
}

// Steps 2 to 5 of exec/loader.hpp, for a file that elf::parse() accepted as
// `image`.
[[nodiscard]] Status load_and_start(lib::StringView name, lib::StringView argument,
                                    lib::Span<const uint8_t> file, const elf::Image& image,
                                    proc::ProcessId& pid, sched::ThreadId& thread,
                                    const proc::SpawnOptions& options, LoadInfo& info) {
    vmm::AddressSpace* space = nullptr;
    if (vmm::AddressSpace::create(space) != vmm::Status::kOk) {
        return Status::kNoMemory;
    }
    for (size_t i = 0; i < image.m_segment_count; ++i) {
        const elf::Segment& segment = image.m_segments[i];
        const uint64_t start = segment.page_start();
        if (space->allocate(mm::VirtAddr{start}, segment.page_end() - start,
                            permissions_of(segment)) != vmm::Status::kOk) {
            vmm::AddressSpace::destroy(space);  // with the segments mapped so far
            return Status::kNoMemory;
        }
        // elf::parse() has checked that the file bytes lie in the file.
        const bool copied = user::copy_into_space(
            *space, segment.m_vaddr,
            file.subspan(static_cast<size_t>(segment.m_offset),
                         static_cast<size_t>(segment.m_filesz)));
        VALK_ASSERT(copied, "exec: a segment's pages are not mapped after allocate()");
    }
    if (space->allocate(mm::VirtAddr{kStackBottom}, kStackSize, vmm::kUser | vmm::kWritable) !=
        vmm::Status::kOk) {
        vmm::AddressSpace::destroy(space);
        return Status::kNoMemory;
    }
    uint64_t rsp = 0;
    const bool written = write_initial_stack(*space, argument, image.m_entry, rsp);
    VALK_ASSERT(written, "exec: the stack is not mapped after allocate()");
    info.m_initial_rsp = rsp;
    info.m_stack_pages = kStackSize / elf::kPageSize;

    user::UserContext context;
    context.m_rip = mm::VirtAddr{image.m_entry};
    context.m_rsp = mm::VirtAddr{rsp};
    // spawn_user() takes the space whatever happens: destroyed on failure.
    info.m_proc_status = proc::spawn_user(name, space, context, pid, thread, options);
    return info.m_proc_status == proc::Status::kOk ? Status::kOk : Status::kNotStarted;
}

// Checks `file` and records the plan in `info`.
[[nodiscard]] Status check(lib::Span<const uint8_t> file, elf::Image& image, LoadInfo& info) {
    info.m_file_size = file.size();
    info.m_elf_status = elf::parse(file, kLimits, image);
    if (info.m_elf_status != elf::Status::kOk) {
        return Status::kBadExecutable;
    }
    info.m_entry = image.m_entry;
    info.m_segment_count = image.m_segment_count;
    for (size_t i = 0; i < image.m_segment_count; ++i) {
        info.m_segments[i] = image.m_segments[i];
    }
    info.m_segment_pages = image.m_pages;
    return Status::kOk;
}

[[nodiscard]] Status spawn(lib::StringView name, lib::StringView argument,
                           lib::Span<const uint8_t> file, proc::ProcessId& pid,
                           sched::ThreadId& thread, const proc::SpawnOptions& options,
                           LoadInfo& info) {
    VALK_ASSERT(user::ready(), "exec: spawn before user::init()");
    elf::Image image;  // 344 bytes
    if (const Status status = check(file, image, info); status != Status::kOk) {
        return status;  // nothing allocated
    }
    return load_and_start(name, argument, file, image, pid, thread, options, info);
}

}  // namespace

lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kFileNotFound:
        return "file not found";
    case Status::kNotAFile:
        return "not a file";
    case Status::kFileTooLarge:
        return "file too large";
    case Status::kReadFailed:
        return "read failed";
    case Status::kBadExecutable:
        return "not a valid executable";
    case Status::kNoMemory:
        return "out of memory";
    case Status::kNotStarted:
        return "process not started";
    }
    return "unknown status";
}

FileImage::~FileImage() {
    heap::kfree(m_data);
}

Status read_file(lib::StringView path, FileImage& out, LoadInfo* info) {
    VALK_ASSERT(out.m_data == nullptr && out.m_size == 0, "exec: read_file() into a used buffer");
    LoadInfo unused;
    LoadInfo& result = info != nullptr ? *info : unused;
    fs::Node* node = nullptr;
    uint64_t size = 0;
    {
        // The VFS is not synchronized: the system services call it with
        // interrupts off too. Nodes are never freed (fs/node.hpp).
        const arch::InterruptGuard guard;
        result.m_fs_status = fs::lookup(path, node);
        if (result.m_fs_status != fs::Status::kOk) {
            return Status::kFileNotFound;
        }
        if (node->type() != fs::NodeType::kFile) {
            return Status::kNotAFile;
        }
        size = node->size();
    }
    result.m_file_size = size;
    if (size > kMaxFileSize) {
        return Status::kFileTooLarge;
    }
    if (size == 0) {
        return Status::kOk;  // empty: elf::parse() says kTooSmall
    }
    out.m_data = static_cast<uint8_t*>(heap::kmalloc(static_cast<size_t>(size)));
    if (out.m_data == nullptr) {
        return Status::kNoMemory;
    }
    out.m_size = static_cast<size_t>(size);
    for (size_t offset = 0; offset < out.m_size;) {
        const size_t want = out.m_size - offset < kReadChunk ? out.m_size - offset : kReadChunk;
        const lib::Span<char> chunk{reinterpret_cast<char*>(out.m_data + offset), want};
        size_t count = 0;
        const arch::InterruptGuard guard;
        result.m_fs_status = node->read(offset, chunk, count);
        if (result.m_fs_status != fs::Status::kOk || count != want || node->size() != size) {
            return Status::kReadFailed;  // the destructor frees the buffer
        }
        offset += count;
    }
    return Status::kOk;
}

Status inspect(lib::Span<const uint8_t> file, elf::Image& image) {
    LoadInfo info;
    return check(file, image, info);
}

Status spawn_elf(lib::StringView path, proc::ProcessId& pid, sched::ThreadId& thread,
                 const proc::SpawnOptions& options, LoadInfo* info) {
    LoadInfo unused;
    LoadInfo& result = info != nullptr ? *info : unused;
    FileImage file;
    if (const Status status = read_file(path, file, &result); status != Status::kOk) {
        return status;
    }
    return spawn(base_name(path), path, file.bytes(), pid, thread, options, result);
}

Status spawn_elf_image(lib::StringView name, lib::Span<const uint8_t> file, proc::ProcessId& pid,
                       sched::ThreadId& thread, const proc::SpawnOptions& options,
                       LoadInfo* info) {
    LoadInfo unused;
    return spawn(name, name, file, pid, thread, options, info != nullptr ? *info : unused);
}

}  // namespace valk::exec
