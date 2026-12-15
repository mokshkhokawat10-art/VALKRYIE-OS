#include "fs/vfs.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "core/log.hpp"
#include "fs/path.hpp"
#include "interrupts/irq.hpp"
#include "process/scheduler.hpp"

namespace valk::fs {

namespace {

// How often a waiter checks that the holder still exists.
constexpr uint64_t kOwnerCheckMs = 100;

// The VFS lock (ROADMAP 9.4): recursive, sleeping. Its fields change with
// interrupts off, the kernel's mutual exclusion on one CPU.
struct Lock {
    sched::ThreadId m_owner = 0;
    uint32_t m_depth = 0;  // 0: free
    sched::WaitQueue m_waiters;
};

constinit Lock vfs_lock;
constinit Node* root_node = nullptr;
constinit MountPoint mounts[kMaxMounts] = {};
constinit size_t mount_total = 0;

[[nodiscard]] bool thread_alive(sched::ThreadId id) {
    sched::ThreadInfo info;
    for (size_t i = 0; sched::thread_info(i, info); ++i) {
        if (info.m_id == id) {
            return info.m_state != sched::ThreadState::kTerminated;
        }
    }
    return false;
}

void acquire() {
    VALK_ASSERT(!irq::in_interrupt(), "vfs: used in an interrupt handler");
    const arch::InterruptGuard guard;
    const sched::ThreadId self = sched::current_id();
    if (vfs_lock.m_depth != 0 && vfs_lock.m_owner == self) {
        ++vfs_lock.m_depth;
        return;
    }
    while (vfs_lock.m_depth != 0) {
        if (!thread_alive(vfs_lock.m_owner)) {
            log::warn("vfs: lock taken over from thread %u, which ended holding it",
                      vfs_lock.m_owner);
            vfs_lock.m_depth = 0;
            break;
        }
        // Before scheduling, and in thread 0, nothing can wait: only one
        // flow runs then, so the lock is never held by another.
        VALK_ASSERT(sched::running() && self != 0, "vfs: lock contended where no thread can wait");
        static_cast<void>(sched::wait_for(vfs_lock.m_waiters, kOwnerCheckMs));
    }
    vfs_lock.m_owner = self;
    vfs_lock.m_depth = 1;
    // From here on the thread finishes what it does to a file system, even if
    // its process is ended meanwhile (ROADMAP 9.6). While it waited above, it
    // could still be ended.
    sched::defer_termination();
}

void release() {
    {
        const arch::InterruptGuard guard;
        VALK_ASSERT(vfs_lock.m_depth != 0 && vfs_lock.m_owner == sched::current_id(),
                    "vfs: lock released by a thread that does not hold it");
        if (--vfs_lock.m_depth != 0) {
            return;
        }
        sched::wake_all(vfs_lock.m_waiters);
    }
    sched::allow_termination();  // does not return if the process has ended
}

// A normalized path: absolute, without "." and "..".
[[nodiscard]] bool is_normalized(lib::StringView path) {
    if (path.empty() || path[0] != '/' || path.size() > kMaxPath) {
        return false;
    }
    PathComponents parts{path};
    lib::StringView name;
    while (parts.next(name)) {
        if (name == "." || name == "..") {
            return false;
        }
    }
    return true;
}

// Whether the normalized `prefix` is `path` or a directory above it.
[[nodiscard]] bool covers(lib::StringView prefix, lib::StringView path) {
    if (prefix.size() == 1) {
        return true;  // "/"
    }
    if (path.size() < prefix.size() || !(path.substr(0, prefix.size()) == prefix)) {
        return false;
    }
    return path.size() == prefix.size() || path[prefix.size()] == '/';
}

// The mount holding `path`: the longest mount point that covers it, or
// kMaxMounts for the root ramfs.
[[nodiscard]] size_t holder(lib::StringView path) {
    size_t best = kMaxMounts;
    size_t best_length = 0;
    for (size_t i = 0; i < mount_total; ++i) {
        const lib::StringView point = mounts[i].path();
        if (point.size() > best_length && covers(point, path)) {
            best = i;
            best_length = point.size();
        }
    }
    return best;
}

[[nodiscard]] size_t exact_mount(lib::StringView path) {
    for (size_t i = 0; i < mount_total; ++i) {
        if (mounts[i].path() == path) {
            return i;
        }
    }
    return kMaxMounts;
}

// Walks the components of `rest` from `node`.
[[nodiscard]] Status walk(Node* node, lib::StringView rest, Node*& out) {
    PathComponents parts{rest};
    lib::StringView name;
    while (parts.next(name)) {
        if (node->type() != NodeType::kDirectory) {
            return Status::kNotDirectory;
        }
        Node* next = nullptr;
        if (const Status status = node->lookup(name, next); status != Status::kOk) {
            return status;
        }
        node = next;
    }
    out = node;
    return Status::kOk;
}

[[nodiscard]] Status check_path(lib::StringView path) {
    if (root_node == nullptr) {
        return Status::kNotMounted;
    }
    return is_normalized(path) ? Status::kOk : Status::kInvalidPath;
}

}  // namespace

VfsGuard::VfsGuard() {
    acquire();
}

VfsGuard::~VfsGuard() {
    release();
}

bool vfs_lock_held() {
    const arch::InterruptGuard guard;
    return vfs_lock.m_depth != 0 && vfs_lock.m_owner == sched::current_id();
}

void mount_root(Node& root) {
    VALK_ASSERT(root_node == nullptr, "vfs: the root is mounted already");
    VALK_ASSERT(root.type() == NodeType::kDirectory, "vfs: the root must be a directory");
    root_node = &root;
}

bool mounted() {
    return root_node != nullptr;
}

Status lookup(lib::StringView path, Node*& out) {
    if (const Status status = check_path(path); status != Status::kOk) {
        return status;
    }
    const size_t index = holder(path);
    if (index == kMaxMounts) {
        return walk(root_node, path, out);
    }
    const lib::StringView point = mounts[index].path();
    return walk(&mounts[index].m_fs->root(), path.substr(point.size(), path.size()), out);
}

Status create(lib::StringView path, NodeType type, Node*& out) {
    if (const Status status = check_path(path); status != Status::kOk) {
        return status;
    }
    lib::StringView parent_path;
    lib::StringView name;
    if (!split_parent(path, parent_path, name) || exact_mount(path) != kMaxMounts) {
        return Status::kExists;  // "/" and the mount points always exist
    }
    Node* parent = nullptr;
    if (const Status status = lookup(parent_path, parent); status != Status::kOk) {
        return status;
    }
    if (parent->type() != NodeType::kDirectory) {
        return Status::kNotDirectory;
    }
    if (const Status status = check_access(policy_of(path), Access::kCreate, 0);
        status != Status::kOk) {
        return status;
    }
    return parent->create(name, type, out);
}

Status make_directories(lib::StringView path, Node*& out) {
    if (const Status status = check_path(path); status != Status::kOk) {
        return status;
    }
    // Each prefix in turn, so that the walk crosses mount points.
    char prefix[kMaxPath + 1] = {};
    size_t length = 0;
    Node* node = root_node;
    PathComponents parts{path};
    lib::StringView name;
    while (parts.next(name)) {
        prefix[length++] = '/';
        for (const char c : name) {
            prefix[length++] = c;
        }
        const lib::StringView current{prefix, length};
        Node* next = nullptr;
        Status status = lookup(current, next);
        if (status == Status::kNotFound) {
            status = create(current, NodeType::kDirectory, next);
        }
        if (status != Status::kOk) {
            return status;
        }
        if (next->type() != NodeType::kDirectory) {
            return Status::kNotDirectory;
        }
        node = next;
    }
    out = node;
    return Status::kOk;
}

Status remove(lib::StringView path) {
    if (const Status status = check_path(path); status != Status::kOk) {
        return status;
    }
    lib::StringView parent_path;
    lib::StringView name;
    if (!split_parent(path, parent_path, name) || exact_mount(path) != kMaxMounts) {
        return Status::kBusy;  // "/" and the mount points stay
    }
    Node* parent = nullptr;
    if (const Status status = lookup(parent_path, parent); status != Status::kOk) {
        return status;
    }
    if (parent->type() != NodeType::kDirectory) {
        return Status::kNotDirectory;
    }
    Node* node = nullptr;
    if (const Status status = parent->lookup(name, node); status != Status::kOk) {
        return status;
    }
    if (const Status status = access(path, *node, Access::kRemove); status != Status::kOk) {
        return status;
    }
    return parent->remove(name);
}

Status rename(lib::StringView from, lib::StringView to) {
    if (const Status status = check_path(from); status != Status::kOk) {
        return status;
    }
    if (const Status status = check_path(to); status != Status::kOk) {
        return status;
    }
    lib::StringView from_parent;
    lib::StringView from_name;
    lib::StringView to_parent;
    lib::StringView to_name;
    if (!split_parent(from, from_parent, from_name) || !split_parent(to, to_parent, to_name)) {
        return Status::kBusy;  // "/" stays
    }
    // A mount point, or a directory with one below it, keeps its path.
    if (holds_mount(from) || exact_mount(to) != kMaxMounts) {
        return Status::kBusy;
    }
    // What does not exist is kNotFound, whatever `to` is: also its own path
    // (ROADMAP 9.6).
    Node* moved = nullptr;
    if (const Status status = lookup(from, moved); status != Status::kOk) {
        return status;
    }
    if (from == to) {
        return Status::kOk;
    }
    if (covers(from, to)) {
        return Status::kInvalidMove;  // into itself or below itself
    }
    if (file_system_of(from) != file_system_of(to)) {
        return Status::kCrossDevice;
    }
    Node* source = nullptr;
    if (const Status status = lookup(from_parent, source); status != Status::kOk) {
        return status;
    }
    Node* target = nullptr;
    if (const Status status = lookup(to_parent, target); status != Status::kOk) {
        return status;
    }
    if (source->type() != NodeType::kDirectory || target->type() != NodeType::kDirectory) {
        return Status::kNotDirectory;
    }
    if (const Status status = check_access(policy_of(from), Access::kRename, 0);
        status != Status::kOk) {
        return status;
    }
    return source->rename(from_name, *target, to_name);
}

Status set_attributes(lib::StringView path, uint32_t attributes) {
    Node* node = nullptr;
    if (const Status status = lookup(path, node); status != Status::kOk) {
        return status;
    }
    if (const Status status = access(path, *node, Access::kSetAttributes); status != Status::kOk) {
        return status;
    }
    return node->set_attributes(attributes);
}

Status access(lib::StringView path, const Node& node, Access what) {
    return check_access(policy_of(path), what, node.attributes());
}

MountPolicy policy_of(lib::StringView path) {
    const size_t index = holder(path);
    if (index == kMaxMounts) {
        return MountPolicy{};
    }
    // A file system that stopped writing after a device error is read-only
    // from then on, however it was mounted (ROADMAP 9.6).
    MountPolicy policy = mounts[index].m_policy;
    policy.m_read_only = policy.m_read_only || mounts[index].m_fs->read_only();
    return policy;
}

Status mount(lib::StringView path, FileSystem& fs, const MountPolicy& policy) {
    if (const Status status = check_path(path); status != Status::kOk) {
        return status;
    }
    if (path.size() == 1 || exact_mount(path) != kMaxMounts) {
        return Status::kBusy;
    }
    for (size_t i = 0; i < mount_total; ++i) {
        if (mounts[i].m_fs == &fs) {
            return Status::kBusy;
        }
    }
    Node* directory = nullptr;
    if (const Status status = lookup(path, directory); status != Status::kOk) {
        return status;
    }
    if (directory->type() != NodeType::kDirectory) {
        return Status::kNotDirectory;
    }
    if (mount_total == kMaxMounts) {
        return Status::kNoSpace;
    }
    MountPoint& entry = mounts[mount_total++];
    entry = MountPoint{};
    for (size_t i = 0; i < path.size(); ++i) {
        entry.m_path[i] = path[i];
    }
    entry.m_path_length = path.size();
    entry.m_fs = &fs;
    entry.m_policy = policy;
    return Status::kOk;
}

Status unmount(lib::StringView path, FileSystem*& out) {
    if (const Status status = check_path(path); status != Status::kOk) {
        return status;
    }
    const size_t index = exact_mount(path);
    if (index == kMaxMounts) {
        return Status::kNotFound;
    }
    for (size_t i = 0; i < mount_total; ++i) {
        if (i != index && covers(path, mounts[i].path())) {
            return Status::kBusy;  // another file system is mounted inside this one
        }
    }
    out = mounts[index].m_fs;
    for (size_t i = index; i + 1 < mount_total; ++i) {
        mounts[i] = mounts[i + 1];
    }
    mounts[--mount_total] = MountPoint{};
    return Status::kOk;
}

size_t mount_count() {
    return mount_total;
}

bool mount_at(size_t index, MountPoint& out) {
    if (index >= mount_total) {
        return false;
    }
    out = mounts[index];
    return true;
}

bool holds_mount(lib::StringView path) {
    if (path.size() == 1) {
        return true;  // "/": the root file system
    }
    for (size_t i = 0; i < mount_total; ++i) {
        if (covers(path, mounts[i].path())) {
            return true;
        }
    }
    return false;
}

FileSystem* mounted_at(lib::StringView path) {
    const size_t index = exact_mount(path);
    return index == kMaxMounts ? nullptr : mounts[index].m_fs;
}

bool mount_point_of(const FileSystem& fs, MountPoint& out) {
    for (size_t i = 0; i < mount_total; ++i) {
        if (mounts[i].m_fs == &fs) {
            out = mounts[i];
            return true;
        }
    }
    return false;
}

FileSystem* file_system_of(lib::StringView path) {
    const size_t index = holder(path);
    return index == kMaxMounts ? nullptr : mounts[index].m_fs;
}

}  // namespace valk::fs
