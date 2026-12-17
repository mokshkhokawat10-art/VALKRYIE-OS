// The open files of every process (ROADMAP 9.6, open_files.hpp).

#include "open_files.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "core/log.hpp"
#include "fs/filesystem.hpp"
#include "fs/node.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "sys/fs.hpp"

namespace valk::services::open_files {

namespace {

struct Table {
    proc::ProcessId m_owner = 0;
    bool m_in_use = false;
    OpenFile m_files[kMaxPerProcess] = {};
};

// Static, as the process table is: opening a file needs no memory for its entry.
constinit Table tables[proc::kMaxProcesses] = {};

[[nodiscard]] Table* table_of(proc::ProcessId pid) {
    for (Table& table : tables) {
        if (table.m_in_use && table.m_owner == pid) {
            return &table;
        }
    }
    return nullptr;
}

// The calling process's table, claimed on its first use.
[[nodiscard]] Table& own_table() {
    const proc::ProcessId self = proc::current_pid();
    if (Table* const table = table_of(self); table != nullptr) {
        return *table;
    }
    Table* unused = nullptr;
    for (Table& table : tables) {
        if (!table.m_in_use) {
            unused = &table;
            break;
        }
    }
    // Only processes that have not ended own a table.
    VALK_ASSERT(unused != nullptr, "files: more tables in use than processes");
    unused->m_owner = self;
    unused->m_in_use = true;
    return *unused;
}

}  // namespace

OpenFile* find(sys::Handle handle) {
    if (handle < kFirstHandle ||
        handle >= kFirstHandle + static_cast<sys::Handle>(kMaxPerProcess)) {
        return nullptr;
    }
    Table* const table = table_of(proc::current_pid());
    if (table == nullptr) {
        return nullptr;
    }
    OpenFile& file = table->m_files[handle - kFirstHandle];
    return file.m_node != nullptr ? &file : nullptr;
}

OpenFile* free_slot(sys::Handle& handle) {
    Table& table = own_table();
    for (size_t i = 0; i < kMaxPerProcess; ++i) {
        if (table.m_files[i].m_node == nullptr) {
            handle = kFirstHandle + static_cast<sys::Handle>(i);
            return &table.m_files[i];
        }
    }
    return nullptr;
}

bool is_open(const fs::Node& node) {
    for (const Table& table : tables) {
        for (const OpenFile& file : table.m_files) {
            if (file.m_node == &node) {
                return true;
            }
        }
    }
    return false;
}

bool is_in_use(const fs::FileSystem& fs) {
    // The reaper may run close_all() between any two instructions of the holder of
    // the VFS lock (ROADMAP 9.7.1): not between the check of an entry and its use.
    const arch::InterruptGuard guard;
    for (const Table& table : tables) {
        for (const OpenFile& file : table.m_files) {
            if (file.m_node != nullptr && file.m_node->file_system() == &fs) {
                return true;
            }
        }
    }
    return false;
}

void close_all(proc::ProcessId pid) {
    Table* const table = table_of(pid);
    if (table == nullptr) {
        return;  // it never opened a file
    }
    size_t left_open = 0;
    for (OpenFile& file : table->m_files) {
        left_open += file.m_node != nullptr ? 1 : 0;
        file = OpenFile{};
    }
    table->m_owner = 0;
    table->m_in_use = false;
    if (left_open != 0) {
        log::info("files: process %u left %u open: closed", pid, left_open);
    }
}

}  // namespace valk::services::open_files
