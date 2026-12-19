// The open files of every process (ROADMAP 9.6, 9.8; open_files.hpp).

#include "open_files.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "core/log.hpp"
#include "fs/filesystem.hpp"
#include "fs/node.hpp"
#include "pipes.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "sys/fs.hpp"

namespace valk::services::open_files {

namespace {

struct Table {
    proc::ProcessId m_owner = 0;
    bool m_in_use = false;
    OpenFile m_files[kMaxPerProcess] = {};
    OpenFile m_streams[2] = {};  // by Stream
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

// Process `pid`'s table, claimed on its first use. With interrupts off: a process
// that starts claims one for its child without the VFS lock.
[[nodiscard]] Table& claim(proc::ProcessId pid) {
    const arch::InterruptGuard guard;
    if (Table* const table = table_of(pid); table != nullptr) {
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
    unused->m_owner = pid;
    unused->m_in_use = true;
    return *unused;
}

// A copy of `file` that holds a reference of its own. Interrupts off.
[[nodiscard]] OpenFile copy_of(const OpenFile& file) {
    if (file.is_pipe()) {
        pipes::add_ref(file.m_pipe, file.pipe_end());
    }
    return file;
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
    return file.in_use() ? &file : nullptr;
}

OpenFile* free_slot(sys::Handle& handle) {
    Table& table = claim(proc::current_pid());
    for (size_t i = 0; i < kMaxPerProcess; ++i) {
        if (!table.m_files[i].in_use()) {
            handle = kFirstHandle + static_cast<sys::Handle>(i);
            return &table.m_files[i];
        }
    }
    return nullptr;
}

void clear(OpenFile& file) {
    const arch::InterruptGuard guard;
    const OpenFile old = file;
    file = OpenFile{};
    if (old.is_pipe()) {
        pipes::release(old.m_pipe, old.pipe_end());
    }
}

PipeLookup take_pipe(sys::Handle handle, uint32_t needed, pipes::PipeId& pipe) {
    const arch::InterruptGuard guard;
    const OpenFile* const file = find(handle);
    if (file == nullptr || !file->is_pipe()) {
        return PipeLookup::kNotPipe;
    }
    if ((file->m_flags & needed) == 0) {
        return PipeLookup::kBadHandle;
    }
    pipes::add_ref(file->m_pipe, file->pipe_end());
    pipe = file->m_pipe;
    return PipeLookup::kPipe;
}

OpenFile* stream(Stream which) {
    const arch::InterruptGuard guard;
    Table* const table = table_of(proc::current_pid());
    if (table == nullptr) {
        return nullptr;
    }
    OpenFile& file = table->m_streams[static_cast<size_t>(which)];
    return file.in_use() ? &file : nullptr;
}

bool stream_pipe(Stream which, pipes::PipeId& pipe) {
    const arch::InterruptGuard guard;
    const OpenFile* const file = stream(which);
    if (file == nullptr || !file->is_pipe()) {
        return false;
    }
    pipes::add_ref(file->m_pipe, file->pipe_end());
    pipe = file->m_pipe;
    return true;
}

void set_stream(Stream which, const OpenFile& file) {
    const arch::InterruptGuard guard;
    OpenFile& slot = claim(proc::current_pid()).m_streams[static_cast<size_t>(which)];
    const OpenFile replacement = copy_of(file);
    clear(slot);
    slot = replacement;
}

void inherit(proc::ProcessId parent, proc::ProcessId child) {
    const arch::InterruptGuard guard;
    const Table* const from = table_of(parent);
    if (from == nullptr || (!from->m_streams[0].in_use() && !from->m_streams[1].in_use())) {
        return;
    }
    Table& to = claim(child);
    to.m_streams[0] = copy_of(from->m_streams[0]);
    to.m_streams[1] = copy_of(from->m_streams[1]);
}

bool is_open(const fs::Node& node) {
    for (const Table& table : tables) {
        for (const OpenFile& file : table.m_streams) {
            if (file.m_node == &node) {
                return true;
            }
        }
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
        for (const OpenFile& file : table.m_streams) {
            if (file.m_node != nullptr && file.m_node->file_system() == &fs) {
                return true;
            }
        }
        for (const OpenFile& file : table.m_files) {
            if (file.m_node != nullptr && file.m_node->file_system() == &fs) {
                return true;
            }
        }
    }
    return false;
}

void close_all(proc::ProcessId pid) {
    const arch::InterruptGuard guard;
    Table* const table = table_of(pid);
    if (table == nullptr) {
        return;  // it never opened a file
    }
    size_t left_open = 0;
    for (OpenFile& file : table->m_files) {
        left_open += file.in_use() ? 1 : 0;
        clear(file);
    }
    for (OpenFile& file : table->m_streams) {
        clear(file);
    }
    table->m_owner = 0;
    table->m_in_use = false;
    if (left_open != 0) {
        log::info("files: process %u left %u open: closed", pid, left_open);
    }
}

}  // namespace valk::services::open_files
