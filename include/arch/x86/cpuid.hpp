#pragma once

// x86 CPUID. Valid in 32-bit and 64-bit mode: the instruction and its 32-bit
// register operands are the same in both.
//
// CPUID itself is not probed (EFLAGS.ID): the 32-bit kernel is built with
// -march=i686, which already requires it, and every x86_64 CPU has it. GCC's
// <cpuid.h> is not used because the kernel includes only four compiler headers
// (CLAUDE.md).

#include <stdint.h>

namespace valk::arch {

struct CpuidRegisters {
    uint32_t m_eax;
    uint32_t m_ebx;
    uint32_t m_ecx;
    uint32_t m_edx;
};

// Executes CPUID with EAX = leaf and ECX = subleaf. EBX can be an output only
// because the kernel is built with -fno-pic: 32-bit PIC code reserves EBX.
[[nodiscard]] inline CpuidRegisters cpuid(uint32_t leaf, uint32_t subleaf = 0) {
    CpuidRegisters regs{};
    asm volatile("cpuid"
                 : "=a"(regs.m_eax), "=b"(regs.m_ebx), "=c"(regs.m_ecx), "=d"(regs.m_edx)
                 : "a"(leaf), "c"(subleaf));
    return regs;
}

// EDX of CPUID leaf 0x80000001, the extended features; 0 on a CPU without that
// leaf. Leaf 0x80000000 reports the highest extended leaf first: a CPU without
// leaf 0x80000001 would return unrelated data for it instead of zeros.
[[nodiscard]] inline uint32_t cpu_extended_features_edx() {
    constexpr uint32_t kExtendedMaxLeaf = 0x8000'0000;
    constexpr uint32_t kExtendedFeatureLeaf = 0x8000'0001;
    if (cpuid(kExtendedMaxLeaf).m_eax < kExtendedFeatureLeaf) {
        return 0;
    }
    return cpuid(kExtendedFeatureLeaf).m_edx;
}

// True if the CPU supports x86_64 long mode: CPUID leaf 0x80000001, EDX bit 29.
[[nodiscard]] inline bool cpu_has_long_mode() {
    constexpr uint32_t kLongModeBit = uint32_t{1} << 29;
    return (cpu_extended_features_edx() & kLongModeBit) != 0;
}

// True if the CPU supports no-execute pages (EFER.NXE, the PTE NX bit):
// CPUID leaf 0x80000001, EDX bit 20.
[[nodiscard]] inline bool cpu_has_nx() {
    constexpr uint32_t kNoExecuteBit = uint32_t{1} << 20;
    return (cpu_extended_features_edx() & kNoExecuteBit) != 0;
}

// True if the CPU supports SYSCALL and SYSRET in 64-bit mode: CPUID leaf
// 0x80000001, EDX bit 11. Intel CPUs report the bit only when asked from
// 64-bit mode, so it means nothing in the 32-bit bootstrap.
[[nodiscard]] inline bool cpu_has_syscall() {
    constexpr uint32_t kSyscallBit = uint32_t{1} << 11;
    return (cpu_extended_features_edx() & kSyscallBit) != 0;
}

}  // namespace valk::arch
