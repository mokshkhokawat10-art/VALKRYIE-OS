#include "memory/kernel_image.hpp"

#include <stdint.h>

#include "memory/layout.hpp"

// Linker and bootstrap symbols: only their addresses mean anything.
extern "C" {
extern const char __kernel_text_start[];
extern const char __kernel_text_end[];
extern const char __kernel_rodata_start[];
extern const char __kernel_rodata_end[];
extern const char __kernel_data_start[];
extern const char __kernel_virt_end[];
extern const char kernel_stack_guard[];
extern const char kernel_stack_bottom[];
extern const char kernel_stack_top[];
}

namespace valk::mm {

namespace {

constexpr uint64_t kPageMask = 4096 - 1;

uint64_t address_of(const char* symbol) {
    return reinterpret_cast<uintptr_t>(symbol);
}

uint64_t page_align_up(uint64_t address) {
    return (address + kPageMask) & ~kPageMask;
}

// A section from its start symbol to the page boundary after its end symbol:
// the next section starts on a page boundary (linker/kernel.ld), so the
// padding belongs to this one.
VirtRange section(const char* start, const char* end) {
    return VirtRange{VirtAddr{address_of(start)}, VirtAddr{page_align_up(address_of(end))}};
}

}  // namespace

VirtRange kernel_text() {
    return section(__kernel_text_start, __kernel_text_end);
}

VirtRange kernel_rodata() {
    return section(__kernel_rodata_start, __kernel_rodata_end);
}

VirtRange kernel_data() {
    return section(__kernel_data_start, __kernel_virt_end);
}

PhysAddr kernel_virt_to_phys(VirtAddr address) {
    return PhysAddr{address.value() - kKernelVirtBase};
}

PhysAddr kernel_phys_end() {
    return kernel_virt_to_phys(VirtAddr{page_align_up(address_of(__kernel_virt_end))});
}

VirtRange kernel_stack() {
    return VirtRange{VirtAddr{address_of(::kernel_stack_bottom)},
                     VirtAddr{address_of(::kernel_stack_top)}};
}

// The global symbol, not this function: hence the :: on the bootstrap's names.
VirtRange kernel_stack_guard() {
    return VirtRange{VirtAddr{address_of(::kernel_stack_guard)},
                     VirtAddr{address_of(::kernel_stack_bottom)}};
}

}  // namespace valk::mm
