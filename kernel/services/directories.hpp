#pragma once

// The current directory of every process (ROADMAP 9.8, ARCHITECTURE.md §8): where
// its relative paths start. Private to kernel/services/. A new process gets its
// parent's (inherit(), the process manager's start hook); a process without an entry
// here is in "/". The paths are normalized, and the directories exist: the file
// services refuse to remove, move or unmount one that a process is in.
//
// An entry is changed by its own process only, under the VFS lock, or with
// interrupts off when a process starts or ends.

#include <stddef.h>

#include "lib/string_view.hpp"
#include "process/process.hpp"
#include "sys/types.hpp"

namespace valk::services::directories {

// As many entries as processes: one is always free.
inline constexpr size_t kMaxEntries = proc::kMaxProcesses;

// The calling process's directory; valid until it changes it.
[[nodiscard]] lib::StringView current();

// Makes `path`, normalized, at most sys::kMaxPath characters, the calling process's.
void set_current(lib::StringView path);

// The start and end hooks' parts. Interrupts off.
void inherit(proc::ProcessId parent, proc::ProcessId child);
void forget(proc::ProcessId pid);

// Copies entry `index` (below kMaxEntries) into `buffer`: its length, 0 if it is
// unused. A copy, because its process may end at any moment.
[[nodiscard]] size_t copy_entry(size_t index, char (&buffer)[sys::kMaxPath + 1]);

}  // namespace valk::services::directories
