#pragma once

// The register dump of panic reports (ROADMAP 2.4, ARCHITECTURE.md §2). Kept
// apart from panic() so that the exception reports (ROADMAP 2.6, 4.3) print
// the same lines.

namespace valk::arch {
struct RegisterState;
}

namespace valk::core {

// Writes `registers` to the log as raw text, on every sink. Eight lines of at
// most 71 columns, so that none wraps on the 80-column console, each indented
// by two spaces. Every value is in upper-case hexadecimal with all its digits:
//   RIP RSP RBP / RAX RBX RCX / RDX RSI RDI / R8 R9 R10 / R11 R12 R13 /
//   R14 R15 RFLAGS / CR0 CR2 CR3 / CR4 and the selectors CS SS DS ES FS GS
// Starts on a fresh line.
void dump_registers(const arch::RegisterState& registers);

}  // namespace valk::core
