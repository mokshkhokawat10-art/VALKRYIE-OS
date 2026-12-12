#include "fs/vfs.hpp"

#include "core/assert.hpp"
#include "fs/path.hpp"

namespace valk::fs {

namespace {

constinit Node* root_node = nullptr;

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

}  // namespace

void mount_root(Node& root) {
    VALK_ASSERT(root_node == nullptr, "vfs: the root is mounted already");
    VALK_ASSERT(root.type() == NodeType::kDirectory, "vfs: the root must be a directory");
    root_node = &root;
}

bool mounted() {
    return root_node != nullptr;
}

Status lookup(lib::StringView path, Node*& out) {
    if (root_node == nullptr) {
        return Status::kNotMounted;
    }
    if (!is_normalized(path)) {
        return Status::kInvalidPath;
    }
    Node* node = root_node;
    PathComponents parts{path};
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

Status create(lib::StringView path, NodeType type, Node*& out) {
    if (root_node == nullptr) {
        return Status::kNotMounted;
    }
    if (!is_normalized(path)) {
        return Status::kInvalidPath;
    }
    lib::StringView parent_path;
    lib::StringView name;
    if (!split_parent(path, parent_path, name)) {
        return Status::kExists;  // "/": the root always exists
    }
    Node* parent = nullptr;
    if (const Status status = lookup(parent_path, parent); status != Status::kOk) {
        return status;
    }
    if (parent->type() != NodeType::kDirectory) {
        return Status::kNotDirectory;
    }
    return parent->create(name, type, out);
}

Status make_directories(lib::StringView path, Node*& out) {
    if (root_node == nullptr) {
        return Status::kNotMounted;
    }
    if (!is_normalized(path)) {
        return Status::kInvalidPath;
    }
    Node* node = root_node;
    PathComponents parts{path};
    lib::StringView name;
    while (parts.next(name)) {
        Node* next = nullptr;
        Status status = node->lookup(name, next);
        if (status == Status::kNotFound) {
            status = node->create(name, NodeType::kDirectory, next);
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

}  // namespace valk::fs
