// The ELF loader (ROADMAP 8.6, exec/loader.hpp).

#include "exec/loader.hpp"

#include <stddef.h>
#include <stdint.h>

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

// How much of a file one VFS read copies, under the VFS lock.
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

// How a program is started: its process's name and its argument list.
struct Command {
    lib::StringView m_name;
    lib::StringView m_path;                         // argv[0]
    lib::Span<const lib::StringView> m_arguments;   // argv[1] onwards

    [[nodiscard]] constexpr size_t argc() const { return m_arguments.size() + 1; }
    [[nodiscard]] constexpr lib::StringView argv(size_t index) const {
        return index == 0 ? m_path : m_arguments[index - 1];
    }
};

// The bytes the argument strings take on the stack, NULs included; 0 if the list
// is not one a program can be given (kBadArguments). The sizes cannot overflow:
// each is compared with what is left.
[[nodiscard]] constexpr size_t argument_bytes(const Command& command) {
    if (command.m_arguments.size() >= kMaxArguments) {
        return 0;
    }
    size_t total = 0;
    for (size_t i = 0; i < command.argc(); ++i) {
        const lib::StringView text = command.argv(i);
        if (text.size() >= kMaxArgumentBytes - total) {
            return 0;
        }
        for (const char c : text) {
            if (c == '\0') {
                return 0;  // the program would see it cut short there
            }
        }
        total += text.size() + 1;
    }
    return total;
}

static_assert(argument_bytes(Command{"a", "/a", {}}) == 3, "a path and its NUL");
static_assert(argument_bytes(Command{"a", {"a\0b", 3}, {}}) == 0, "no NUL inside an argument");

// The System V initial process stack (x86-64 psABI §3.4.1), at the top of the
// stack, which is mapped and zeroed: from RSP up, argc, argv[0] to
// argv[argc - 1], the NULL that ends argv, the NULL that ends the (empty)
// environment, and the auxiliary vector; above them the `text_bytes` of the
// argument strings, and an 8-byte zero end marker just below kStackTop. RSP, at
// argc, is 16-byte aligned, as the psABI asks at process entry. False if the
// stack is not mapped (a bug).
[[nodiscard]] bool write_initial_stack(const vmm::AddressSpace& space, const Command& command,
                                       size_t text_bytes, uint64_t entry, uint64_t& rsp) {
    const uint64_t text_at =
        (kStackTop - sizeof(uint64_t) - text_bytes) & ~(user::kStackAlignment - 1);
    constexpr size_t kVectorWords = 6;  // the auxiliary vector below
    uint64_t words[1 + kMaxArguments + 2 + kVectorWords] = {};
    size_t count = 0;
    words[count++] = command.argc();
    uint64_t string_at = text_at;
    for (size_t i = 0; i < command.argc(); ++i) {
        const lib::StringView text = command.argv(i);
        if (!user::copy_into_space(
                space, string_at,
                {reinterpret_cast<const uint8_t*>(text.data()), text.size()})) {
            return false;
        }
        words[count++] = string_at;
        string_at += text.size() + 1;  // its NUL is in the zeroed page already
    }
    count += 2;  // two zero words: the end of argv, and of envp, which is empty
    words[count++] = kAuxPageSize;
    words[count++] = elf::kPageSize;
    words[count++] = kAuxEntry;
    words[count++] = entry;
    words[count++] = kAuxNull;
    words[count++] = 0;
    const size_t bytes = count * sizeof(uint64_t);
    rsp = (text_at - bytes) & ~(user::kStackAlignment - 1);
    return user::copy_into_space(space, rsp, {reinterpret_cast<const uint8_t*>(words), bytes});
}

// Steps 2 to 5 of exec/loader.hpp, for a file that elf::parse() accepted as
// `image`.
[[nodiscard]] Status load_and_start(const Command& command, size_t text_bytes,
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
    const bool written = write_initial_stack(*space, command, text_bytes, image.m_entry, rsp);
    VALK_ASSERT(written, "exec: the stack is not mapped after allocate()");
    info.m_initial_rsp = rsp;
    info.m_stack_pages = kStackSize / elf::kPageSize;

    user::UserContext context;
    context.m_rip = mm::VirtAddr{image.m_entry};
    context.m_rsp = mm::VirtAddr{rsp};
    // spawn_user() takes the space whatever happens: destroyed on failure.
    info.m_proc_status = proc::spawn_user(command.m_name, space, context, pid, thread, options);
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

[[nodiscard]] Status spawn(const Command& command, lib::Span<const uint8_t> file,
                           proc::ProcessId& pid, sched::ThreadId& thread,
                           const proc::SpawnOptions& options, LoadInfo& info) {
    VALK_ASSERT(user::ready(), "exec: spawn before user::init()");
    const size_t text_bytes = argument_bytes(command);
    if (text_bytes == 0) {
        return Status::kBadArguments;
    }
    elf::Image image;  // 344 bytes
    if (const Status status = check(file, image, info); status != Status::kOk) {
        return status;  // nothing allocated
    }
    return load_and_start(command, text_bytes, file, image, pid, thread, options, info);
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
    case Status::kBadArguments:
        return "too many or too long arguments";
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
    // The VFS lock for the whole read (ROADMAP 9.4): a node of a disk file
    // system lives only while its volume is mounted, and the lock keeps an
    // unmount out until the file is in memory.
    const fs::VfsGuard guard;
    fs::Node* node = nullptr;
    result.m_fs_status = fs::lookup(path, node);
    if (result.m_fs_status != fs::Status::kOk) {
        return Status::kFileNotFound;
    }
    if (node->type() != fs::NodeType::kFile) {
        return Status::kNotAFile;
    }
    const uint64_t size = node->size();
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

Status spawn_elf(lib::StringView path, lib::Span<const lib::StringView> arguments,
                 proc::ProcessId& pid, sched::ThreadId& thread,
                 const proc::SpawnOptions& options, LoadInfo* info) {
    LoadInfo unused;
    LoadInfo& result = info != nullptr ? *info : unused;
    FileImage file;
    if (const Status status = read_file(path, file, &result); status != Status::kOk) {
        return status;
    }
    return spawn(Command{base_name(path), path, arguments}, file.bytes(), pid, thread, options,
                 result);
}

Status spawn_elf(lib::StringView path, proc::ProcessId& pid, sched::ThreadId& thread,
                 const proc::SpawnOptions& options, LoadInfo* info) {
    return spawn_elf(path, {}, pid, thread, options, info);
}

Status spawn_elf_image(lib::StringView name, lib::Span<const uint8_t> file, proc::ProcessId& pid,
                       sched::ThreadId& thread, const proc::SpawnOptions& options,
                       LoadInfo* info) {
    LoadInfo unused;
    return spawn(Command{name, name, {}}, file, pid, thread, options,
                 info != nullptr ? *info : unused);
}

}  // namespace valk::exec
