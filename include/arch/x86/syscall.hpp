#pragma once

// The SYSCALL and SYSRET instructions (ROADMAP 8.5A, ARCHITECTURE.md §9): the
// model-specific registers that configure them and the selectors the CPU
// derives from STAR (Intel SDM Vol. 2B, SYSCALL and SYSRET; AMD APM Vol. 2,
// 6.1.1). Constants only, valid in 32-bit and 64-bit mode; only the x86_64
// kernel programs them (kernel/interrupts/syscall_entry.cpp).

#include <stdint.h>

namespace valk::arch {

// EFER.SCE: SYSCALL and SYSRET are enabled. Without it both raise #UD.
inline constexpr uint64_t kEferSyscallEnable = uint64_t{1} << 0;

inline constexpr uint32_t kMsrStar = 0xC000'0081;   // the selectors of SYSCALL and SYSRET
inline constexpr uint32_t kMsrLstar = 0xC000'0082;  // SYSCALL's target RIP from 64-bit mode
inline constexpr uint32_t kMsrCstar = 0xC000'0083;  // the same from compatibility mode
inline constexpr uint32_t kMsrFmask = 0xC000'0084;  // the RFLAGS bits SYSCALL clears

// STAR: bits 47-32 are the selector SYSCALL loads into CS (SS gets it + 8);
// bits 63-48 the base from which 64-bit SYSRET loads SS (base + 8) and CS
// (base + 16), both with RPL 3. Bits 31-0 serve 32-bit SYSCALL only: 0.
[[nodiscard]] constexpr uint64_t star_value(uint16_t syscall_cs, uint16_t sysret_base) {
    return uint64_t{sysret_base} << 48 | uint64_t{syscall_cs} << 32;
}

// The selectors each instruction loads, computed from STAR as the CPU does.
// SYSCALL clears the RPL bits; SYSRET sets them. Neither reads the GDT: they
// load fixed descriptor attributes, so the GDT entries must match them
// (flat 64-bit code and data, DPL 0 for SYSCALL and DPL 3 for SYSRET).
[[nodiscard]] constexpr uint16_t syscall_code_selector(uint64_t star) {
    return static_cast<uint16_t>((star >> 32) & 0xFFFC);
}
[[nodiscard]] constexpr uint16_t syscall_stack_selector(uint64_t star) {
    return static_cast<uint16_t>(((star >> 32) + 8) & 0xFFFC);
}
[[nodiscard]] constexpr uint16_t sysret_code_selector(uint64_t star) {
    return static_cast<uint16_t>((((star >> 48) & 0xFFFF) + 16) | 3);
}
[[nodiscard]] constexpr uint16_t sysret_stack_selector(uint64_t star) {
    return static_cast<uint16_t>((((star >> 48) & 0xFFFF) + 8) | 3);
}

// RFLAGS bits (Intel SDM Vol. 1, 3.4.3) that the SYSCALL path deals with.
inline constexpr uint64_t kRflagsCarryFlag = uint64_t{1} << 0;
inline constexpr uint64_t kRflagsAlwaysOne = uint64_t{1} << 1;
inline constexpr uint64_t kRflagsParityFlag = uint64_t{1} << 2;
inline constexpr uint64_t kRflagsAdjustFlag = uint64_t{1} << 4;
inline constexpr uint64_t kRflagsZeroFlag = uint64_t{1} << 6;
inline constexpr uint64_t kRflagsSignFlag = uint64_t{1} << 7;
inline constexpr uint64_t kRflagsTrapFlag = uint64_t{1} << 8;
inline constexpr uint64_t kRflagsInterruptFlag = uint64_t{1} << 9;
inline constexpr uint64_t kRflagsDirectionFlag = uint64_t{1} << 10;
inline constexpr uint64_t kRflagsOverflowFlag = uint64_t{1} << 11;
inline constexpr uint64_t kRflagsIoPrivilege = uint64_t{3} << 12;
inline constexpr uint64_t kRflagsNestedTask = uint64_t{1} << 14;
inline constexpr uint64_t kRflagsResumeFlag = uint64_t{1} << 16;
inline constexpr uint64_t kRflagsAlignmentCheck = uint64_t{1} << 18;
inline constexpr uint64_t kRflagsIdentification = uint64_t{1} << 21;

// FMASK: what SYSCALL clears in RFLAGS on entry. IF, so that the entry stub
// runs with interrupts off until it is on the kernel stack; TF, so that a
// program's single-stepping stops before the kernel; DF, which the ABI wants
// clear; IOPL, NT, RF and AC, which kernel code must not inherit.
inline constexpr uint64_t kSyscallMaskedRflags =
    kRflagsTrapFlag | kRflagsInterruptFlag | kRflagsDirectionFlag | kRflagsIoPrivilege |
    kRflagsNestedTask | kRflagsResumeFlag | kRflagsAlignmentCheck;

// The end of the lower canonical half. SYSRET loads RIP from RCX; on Intel
// CPUs a non-canonical RCX makes it raise #GP in ring 0 after the user's RSP
// is already loaded, so the kernel would take the fault on a stack the program
// chose. A return address below this is canonical, and SYSRET to it is safe:
// at worst the program faults there in ring 3.
inline constexpr uint64_t kLowerCanonicalEnd = uint64_t{1} << 47;

[[nodiscard]] constexpr bool sysret_safe_rip(uint64_t rip) {
    return rip < kLowerCanonicalEnd;
}

// The RFLAGS bits SYSRET may give back to ring 3 as the program had them: the
// status flags and the ones a ring-3 program can set itself with POPF (TF, DF,
// NT, AC, ID). Never IOPL, RF, VM, VIF or VIP; IF is always set on the way back.
inline constexpr uint64_t kSysretKeptRflags =
    kRflagsCarryFlag | kRflagsParityFlag | kRflagsAdjustFlag | kRflagsZeroFlag | kRflagsSignFlag |
    kRflagsTrapFlag | kRflagsDirectionFlag | kRflagsOverflowFlag | kRflagsNestedTask |
    kRflagsAlignmentCheck | kRflagsIdentification;

// The RFLAGS that SYSRET loads (from R11) for a program that entered with
// `rflags`: its own flags of kSysretKeptRflags, with IF and the reserved bit 1
// set and everything else clear.
[[nodiscard]] constexpr uint64_t sysret_rflags(uint64_t rflags) {
    return (rflags & kSysretKeptRflags) | kRflagsInterruptFlag | kRflagsAlwaysOne;
}

static_assert((kSysretKeptRflags & (kRflagsIoPrivilege | kRflagsInterruptFlag)) == 0,
              "SYSRET never takes IOPL or IF from the program");
static_assert(sysret_rflags(~uint64_t{0}) == (kSysretKeptRflags | kRflagsInterruptFlag |
                                              kRflagsAlwaysOne),
              "nothing outside the kept flags survives");

}  // namespace valk::arch
