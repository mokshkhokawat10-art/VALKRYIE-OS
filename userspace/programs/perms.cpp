// perms (ROADMAP 8.6): page permissions in an ELF process. The kernel refuses
// to read kernel memory for it (write() from a kernel address), and its own
// read-only data segment is mapped without write access: the write below ends
// the program with a page fault (exit code 128 + 14 = 142), and the kernel
// goes on. The demonstration expects exactly that.

#include "user/ulib.hpp"

using namespace valk;

namespace {

// .rodata: the loader maps it user, read-only, no-execute.
constexpr uint64_t kReadOnly[4] = {1, 2, 3, 4};

// A write the compiler cannot drop or prove pointless.
void store(volatile uint64_t* target, uint64_t value) {
    *target = value;
}

}  // namespace

int main() {
    const ulib::ProcessId pid = ulib::getpid();
    constexpr uint64_t kKernelAddress = 0xFFFF'FFFF'8010'0000;  // the kernel image
    const ulib::Result<size_t> refused =
        ulib::write(1, reinterpret_cast<const void*>(kKernelAddress), 16);
    ulib::require(!refused.ok() && refused.error() == ulib::Error::kBadAddress,
                  "the kernel will not read its own memory for a program");
    ulib::println("perms %u: write() from kernel address 0x%X: %s (%d)", pid, kKernelAddress,
                  ulib::error_name(refused.error()), ulib::error_code(refused.error()));

    // The const_cast is the point: the page is read-only, not just the type.
    volatile uint64_t* const target = const_cast<uint64_t*>(&kReadOnly[1]);
    ulib::println("perms %u: now writing to my read-only data at %p; this must fault", pid,
                  target);
    store(target, 42);
    ulib::println("perms %u: the write went through: the segment is writable", pid);
    return 1;
}
