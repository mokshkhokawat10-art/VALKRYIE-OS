#pragma once

// The command shell (ROADMAP Day 5, ARCHITECTURE.md §9): a system service in
// userspace/shell/, run by kmain as a kernel thread. It reads lines through
// sys::read_line() and runs built-in commands, using only the system service
// API (include/sys/).

namespace valk::shell {

// The shell's thread entry: greets, then reads and runs commands until input
// fails (no keyboard). `arg` is unused.
void main(void* arg);

}  // namespace valk::shell
