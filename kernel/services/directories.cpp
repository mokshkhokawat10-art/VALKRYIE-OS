// The current directory of every process (ROADMAP 9.8, directories.hpp).

#include "directories.hpp"

#include <stddef.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "lib/string_view.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "sys/types.hpp"

namespace valk::services::directories {

namespace {

struct Entry {
    proc::ProcessId m_owner = 0;
    bool m_in_use = false;
    size_t m_size = 0;
    char m_path[sys::kMaxPath + 1] = {};
};

constinit Entry entries[kMaxEntries] = {};

[[nodiscard]] Entry* entry_of(proc::ProcessId pid) {
    for (Entry& entry : entries) {
        if (entry.m_in_use && entry.m_owner == pid) {
            return &entry;
        }
    }
    return nullptr;
}

// Interrupts off.
void store(proc::ProcessId pid, lib::StringView path) {
    Entry* entry = entry_of(pid);
    for (size_t i = 0; entry == nullptr && i < kMaxEntries; ++i) {
        entry = entries[i].m_in_use ? nullptr : &entries[i];
    }
    VALK_ASSERT(entry != nullptr && path.size() <= sys::kMaxPath,
                "files: no room for a current directory");
    entry->m_owner = pid;
    entry->m_in_use = true;
    entry->m_size = path.size();
    sys::copy_string(path, entry->m_path);
}

}  // namespace

lib::StringView current() {
    const arch::InterruptGuard guard;
    const Entry* const entry = entry_of(proc::current_pid());
    return entry != nullptr ? lib::StringView{entry->m_path, entry->m_size} : lib::StringView{"/"};
}

void set_current(lib::StringView path) {
    const arch::InterruptGuard guard;
    store(proc::current_pid(), path);
}

void inherit(proc::ProcessId parent, proc::ProcessId child) {
    const Entry* const entry = entry_of(parent);
    if (entry != nullptr) {
        store(child, lib::StringView{entry->m_path, entry->m_size});
    }
}

void forget(proc::ProcessId pid) {
    if (Entry* const entry = entry_of(pid); entry != nullptr) {
        entry->m_in_use = false;
        entry->m_owner = 0;
        entry->m_size = 0;
    }
}

size_t copy_entry(size_t index, char (&buffer)[sys::kMaxPath + 1]) {
    const arch::InterruptGuard guard;
    const Entry& entry = entries[index];
    if (!entry.m_in_use) {
        return 0;
    }
    sys::copy_string(lib::StringView{entry.m_path, entry.m_size}, buffer);
    return entry.m_size;
}

}  // namespace valk::services::directories
