#include "process/user_mode.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "arch/x86/paging.hpp"
#include "core/assert.hpp"
#include "core/gdt.hpp"
#include "core/log.hpp"
#include "interrupts/idt.hpp"
#include "interrupts/interrupt_frame.hpp"
#include "interrupts/user_entry.hpp"
#include "interrupts/vectors.hpp"
#include "lib/bytes.hpp"
#include "memory/address.hpp"
#include "memory/address_space.hpp"
#include "memory/layout.hpp"
#include "memory/phys_map.hpp"
#include "memory/vmm.hpp"
#include "process/user_context.hpp"
#include "process_control_block.hpp"

namespace valk::user {

namespace {

// The flat programs' layout as a context, checked at compile time: the entry
// and the stack top that spawn_flat() uses are valid, and the frame they make
// is one that returns to ring 3.
constexpr UserContext kSampleContext{mm::VirtAddr{kCodeBase}, mm::VirtAddr{kStackTop}};
static_assert(is_valid_context(kSampleContext), "a flat program's entry context is valid");
static_assert(intr::from_user(to_frame(kSampleContext)), "the entry frame returns to ring 3");
static_assert(to_frame(kSampleContext).m_rflags == 0x202, "IF and bit 1, IOPL 0, nothing else");
static_assert(!is_valid_context(UserContext{mm::VirtAddr{kCodeBase}, mm::VirtAddr{kStackTop - 8}}),
              "an unaligned stack is refused");
static_assert(!is_valid_context(UserContext{mm::VirtAddr{mm::kKernelHalfBase},
                                            mm::VirtAddr{kStackTop}}),
              "a kernel entry point is refused");

constinit bool initialized = false;

// Whether every level of `walk` is present and lets ring 3 at the page, with
// write access at every level if `write`, and no NX at any level if `execute`.
[[nodiscard]] bool user_page(const vmm::Translation& walk, bool write, bool execute) {
    if (!walk.m_mapped || walk.m_levels == 0) {
        return false;
    }
    for (uint8_t level = 0; level < walk.m_levels; ++level) {
        const uint64_t entry = walk.m_entries[level];
        if ((entry & arch::kPtePresent) == 0 || (entry & arch::kPteUser) == 0) {
            return false;
        }
        if (write && (entry & arch::kPteWritable) == 0) {
            return false;
        }
        if (execute && (entry & arch::kPteNoExecute) != 0) {
            return false;
        }
    }
    return true;
}

// The page-fault error code, in words, for the report.
void report_page_fault(uint64_t error_code, uint64_t address) {
    const bool present = (error_code & arch::kPageFaultPresent) != 0;
    const bool write = (error_code & arch::kPageFaultWrite) != 0;
    const bool fetch = (error_code & arch::kPageFaultInstructionFetch) != 0;
    const lib::StringView access = fetch ? "instruction fetch" : (write ? "write" : "read");
    const lib::StringView what =
        present ? lib::StringView{"the page does not allow it"} : lib::StringView{"not mapped"};
    const lib::StringView where = address >= mm::kKernelHalfBase
                                      ? lib::StringView{" (kernel memory)"}
                                      : lib::StringView{};
    log::warn("user:   %s of 0x%016X%s: %s", access, address, where, what);
}

// An exception of a ring-3 program (intr::UserExceptionHandler): reports it
// and ends the program's process. It runs on the thread's kernel stack, in the
// thread. Ring 3 holds nothing of the kernel's, so the report and the end run
// as any kernel code of the thread does, with interrupts on.
void on_user_exception(intr::InterruptFrame& frame, uint64_t fault_address) {
    proc::FaultInfo fault;
    fault.m_thread = sched::current_id();
    fault.m_vector = static_cast<uint8_t>(frame.m_vector);
    fault.m_error_code = frame.m_error_code;
    fault.m_rip = frame.m_rip;
    fault.m_rsp = frame.m_rsp;
    fault.m_address = fault_address;
    arch::enable_interrupts();

    const proc::ProcessId pid = proc::current_pid();
    proc::ProcessInfo info;
    const bool found = proc::find(pid, info);
    log::warn("user: process %u \"%s\", thread %u: %s in ring 3 at RIP 0x%016X, RSP 0x%016X, "
              "error code 0x%X",
              pid, found ? info.m_name : "?", fault.m_thread,
              intr::exception_name(fault.m_vector), fault.m_rip, fault.m_rsp,
              fault.m_error_code);
    if (fault.m_vector == intr::kPageFault) {
        report_page_fault(fault.m_error_code, fault.m_address);
    }
    log::warn("user: process %u ended by the fault, exit code %d", pid,
              proc::fault_exit_code(fault.m_vector));
    proc::detail::exit_on_fault(fault);
}

// A system call (intr::SystemCallHandler), on the calling thread's kernel
// stack. The frame holds the caller's registers: the number in RAX, the result
// goes back in RAX, and nothing else changes.
void on_system_call(intr::InterruptFrame& frame) {
    arch::enable_interrupts();
    if (frame.m_rax == static_cast<uint64_t>(SystemCall::kExit)) {
        const auto code = static_cast<int32_t>(static_cast<uint32_t>(frame.m_rdi));
        log::info("user: process %u exits with code %d", proc::current_pid(), code);
        proc::exit(code);
    }
    frame.m_rax = static_cast<uint64_t>(kErrorNoSuchCall);
    arch::disable_interrupts();  // as the stub entered: the return pops the frame
}

// Copies `code` to `virt` in `space`, which maps it, through the direct map:
// the user mapping of code is never writable, not even while it is loaded.
[[nodiscard]] bool copy_into(const vmm::AddressSpace& space, uint64_t virt,
                             lib::Span<const uint8_t> code) {
    size_t done = 0;
    while (done < code.size()) {
        const uint64_t at = virt + done;
        const uint64_t in_page = arch::kPageSize - (at & (arch::kPageSize - 1));
        const size_t chunk = code.size() - done < in_page ? code.size() - done : in_page;
        const vmm::Translation walk = space.translate(mm::VirtAddr{at});
        mm::VirtAddr target;
        if (!walk.m_mapped || !mm::phys_to_virt(walk.m_phys, chunk, target)) {
            return false;
        }
        lib::copy_bytes_forward(target.as_ptr<unsigned char>(), code.data() + done, chunk);
        done += chunk;
    }
    return true;
}

// The demonstration programs, machine code for kCodeBase.
//
// "ring3-exit": an unknown system call first, which must return
// kErrorNoSuchCall in RAX, so the way back to ring 3 is used; then
// 10 + 9 + ... + 1 into EAX, through the user stack into RDI, and exit(55).
// If the unknown call returned anything else, ud2 ends it as faulted.
constexpr uint8_t kExitProgram[] = {
    0xB8, 0xE8, 0x03, 0x00, 0x00,  // 00 mov eax, 1000         no such call
    0xCD, 0x80,                    // 05 int 0x80              RAX = -1
    0x48, 0x83, 0xF8, 0xFF,        // 07 cmp rax, -1
    0x75, 0x11,                    // 0B jne 0x1E (fail)
    0xB9, 0x0A, 0x00, 0x00, 0x00,  // 0D mov ecx, 10
    0x31, 0xC0,                    // 12 xor eax, eax
    0x01, 0xC8,                    // 14 add eax, ecx          (sum)
    0xE2, 0xFC,                    // 16 loop 0x14 (sum)       RCX 10 down to 1: EAX = 55
    0x50,                          // 18 push rax              into the user stack
    0x5F,                          // 19 pop rdi               the exit code
    0x31, 0xC0,                    // 1A xor eax, eax          SystemCall::kExit
    0xCD, 0x80,                    // 1C int 0x80              does not return
    0x0F, 0x0B,                    // 1E ud2                   (fail): #UD
};
static_assert(sizeof(kExitProgram) == 0x20, "the jump offsets assume this size");
static_assert(intr::kSystemCall == 0x80 && static_cast<uint64_t>(SystemCall::kExit) == 0 &&
                  kErrorNoSuchCall == -1,
              "kExitProgram encodes these values");

constexpr uint8_t byte_of(uint64_t value, unsigned index) {
    return static_cast<uint8_t>(value >> (8 * index));
}

// "ring3-fault": reads the first byte of the direct map. That is kernel
// memory, which no entry lets ring 3 at, mapped or not: the page fault ends
// the program, and the ud2 is not reached.
constexpr uint64_t kKernelAddress = mm::kDirectMapBase;
constexpr uint8_t kFaultProgram[] = {
    0x48, 0xB8,                                           // 00 mov rax, imm64
    byte_of(kKernelAddress, 0), byte_of(kKernelAddress, 1), byte_of(kKernelAddress, 2),
    byte_of(kKernelAddress, 3), byte_of(kKernelAddress, 4), byte_of(kKernelAddress, 5),
    byte_of(kKernelAddress, 6), byte_of(kKernelAddress, 7),  //    kKernelAddress
    0x48, 0x8B, 0x00,                                     // 0A mov rax, [rax]     #PF
    0x0F, 0x0B,                                           // 0D ud2
};

constexpr FlatProgram kDemoPrograms[] = {
    {"ring3-exit", lib::Span<const uint8_t>{kExitProgram}, 0},
    {"ring3-fault", lib::Span<const uint8_t>{kFaultProgram}, 0},
};

}  // namespace

bool entry_is_mapped(const vmm::AddressSpace& space, const UserContext& context) {
    // The first instruction's page, and the page that the first push writes.
    const vmm::Translation code = space.translate(context.m_rip);
    const vmm::Translation stack = space.translate(mm::VirtAddr{context.m_rsp.value() - 8});
    return user_page(code, false, true) && user_page(stack, true, false);
}

void init() {
    VALK_ASSERT(!initialized, "user: init() called twice");
    VALK_ASSERT(gdt::ready() && idt::ready(), "user: init() before gdt::init() and idt::init()");
    VALK_ASSERT(!arch::interrupts_enabled(), "user: init() with interrupts on");
    intr::set_user_exception_handler(&on_user_exception);
    intr::set_system_call_handler(&on_system_call);
    initialized = true;
}

bool ready() {
    return initialized;
}

proc::Status spawn_flat(const FlatProgram& program, proc::ProcessId& pid, sched::ThreadId& thread,
                        const proc::SpawnOptions& options) {
    VALK_ASSERT(initialized, "user: spawn_flat() before init()");
    const uint64_t size = program.m_code.size();
    if (size == 0 || size > kMaxCodeSize || program.m_entry >= size) {
        return proc::Status::kBadUserContext;
    }
    vmm::AddressSpace* space = nullptr;
    if (vmm::AddressSpace::create(space) != vmm::Status::kOk) {
        return proc::Status::kNoMemory;
    }
    // Zeroed frames that the space owns, freed with it. Code: user, read and
    // execute; it is written through the direct map. Stack: user, read and
    // write, NX.
    const uint64_t code_bytes = (size + arch::kPageSize - 1) & ~(arch::kPageSize - 1);
    if (space->allocate(mm::VirtAddr{kCodeBase}, code_bytes, vmm::kUser | vmm::kExecutable) !=
            vmm::Status::kOk ||
        !copy_into(*space, kCodeBase, program.m_code) ||
        space->allocate(mm::VirtAddr{kStackTop - kStackSize}, kStackSize,
                        vmm::kUser | vmm::kWritable) != vmm::Status::kOk) {
        vmm::AddressSpace::destroy(space);  // never loaded
        return proc::Status::kNoMemory;
    }
    UserContext context;
    context.m_rip = mm::VirtAddr{kCodeBase + program.m_entry};
    context.m_rsp = mm::VirtAddr{kStackTop};
    return proc::spawn_user(program.m_name, space, context, pid, thread, options);
}

void start_demos() {
    VALK_ASSERT(initialized, "user: start_demos() before init()");
    for (const FlatProgram& program : kDemoPrograms) {
        proc::ProcessId pid = 0;
        sched::ThreadId thread = 0;
        if (const proc::Status status = spawn_flat(program, pid, thread);
            status != proc::Status::kOk) {
            log::warn("user: \"%s\" not started: %s", program.m_name, proc::status_name(status));
            continue;
        }
        log::info("user: \"%s\" starts in ring 3: process %u, thread %u, %u bytes at 0x%016X, "
                  "stack below 0x%016X",
                  program.m_name, pid, thread, program.m_code.size(), kCodeBase + program.m_entry,
                  kStackTop);
    }
}

}  // namespace valk::user
