#include "fs/ramfs.hpp"

#include <stddef.h>
#include <stdint.h>

#include "fs/path.hpp"
#include "memory/heap.hpp"

namespace valk::fs::ramfs {

namespace {

constexpr uint64_t kMinCapacity = 64;

constinit uint64_t next_id = 1;
constinit Stats totals;

void copy_chars(char* destination, const char* source, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        destination[i] = source[i];
    }
}

// What files and directories share: the name, the id and the sibling link.
class RamNode : public Node {
public:
    [[nodiscard]] lib::StringView name() const final { return {m_name, m_name_size}; }
    [[nodiscard]] uint64_t id() const final { return m_id; }

    RamNode* m_next_sibling = nullptr;  // in the parent's sorted list

    // Precondition: is_valid_name(name). ROADMAP 9.5 (rename).
    void set_name(lib::StringView name) {
        m_name_size = name.size() < kMaxName ? name.size() : kMaxName;
        copy_chars(m_name, name.data(), m_name_size);
        m_name[m_name_size] = '\0';
    }

protected:
    explicit RamNode(lib::StringView name)
        : m_name_size(name.size() < kMaxName ? name.size() : kMaxName), m_id(next_id++) {
        copy_chars(m_name, name.data(), m_name_size);
    }
    ~RamNode() = default;

private:
    char m_name[kMaxName + 1] = {};
    size_t m_name_size;
    uint64_t m_id;
};

class RamFile final : public RamNode {
public:
    // Precondition: is_valid_name(name).
    explicit RamFile(lib::StringView name) : RamNode(name) {}

    [[nodiscard]] NodeType type() const override { return NodeType::kFile; }
    [[nodiscard]] uint64_t size() const override { return m_size; }

    [[nodiscard]] Status read(uint64_t offset, lib::Span<char> out, size_t& count) override {
        count = 0;
        if (offset >= m_size) {
            return Status::kOk;
        }
        const uint64_t left = m_size - offset;
        count = out.size() < left ? out.size() : static_cast<size_t>(left);
        copy_chars(out.data(), m_data + offset, count);
        return Status::kOk;
    }

    [[nodiscard]] Status write(uint64_t offset, lib::StringView data, size_t& count) override {
        count = 0;
        if (offset > m_size) {
            return Status::kInvalidOffset;
        }
        const uint64_t end = offset + data.size();
        if (end > m_capacity && !grow(end)) {
            return Status::kNoMemory;
        }
        copy_chars(m_data + offset, data.data(), data.size());
        if (end > m_size) {
            totals.m_bytes += end - m_size;
            m_size = end;
        }
        count = data.size();
        return Status::kOk;
    }

    [[nodiscard]] Status truncate(uint64_t length) override {
        if (length > m_size) {
            return Status::kInvalidOffset;
        }
        totals.m_bytes -= m_size - length;
        m_size = length;
        return Status::kOk;
    }

    [[nodiscard]] Status lookup(lib::StringView, Node*&) override {
        return Status::kNotDirectory;
    }
    [[nodiscard]] Status child_at(size_t, Node*&) override { return Status::kNotDirectory; }
    [[nodiscard]] Status create(lib::StringView, NodeType, Node*&) override {
        return Status::kNotDirectory;
    }
    [[nodiscard]] Status remove(lib::StringView) override { return Status::kNotDirectory; }
    [[nodiscard]] Status rename(lib::StringView, Node&, lib::StringView) override {
        return Status::kNotDirectory;
    }

    // A removed file: out of the counters (ROADMAP 9.4), its contents freed.
    // The node stays, as an empty file (RamDirectory::remove()).
    void forget() {
        totals.m_bytes -= m_size;
        --totals.m_files;
        heap::kfree(m_data);
        m_data = nullptr;
        m_size = 0;
        m_capacity = 0;
    }

private:
    // A block of at least `needed` bytes, the contents moved over.
    [[nodiscard]] bool grow(uint64_t needed) {
        uint64_t capacity = m_capacity * 2;
        if (capacity < needed) {
            capacity = needed;
        }
        if (capacity < kMinCapacity) {
            capacity = kMinCapacity;
        }
        auto* const block = static_cast<char*>(heap::kmalloc(static_cast<size_t>(capacity)));
        if (block == nullptr) {
            return false;
        }
        copy_chars(block, m_data, static_cast<size_t>(m_size));
        heap::kfree(m_data);
        m_data = block;
        m_capacity = capacity;
        return true;
    }

    char* m_data = nullptr;
    uint64_t m_size = 0;
    uint64_t m_capacity = 0;
};

class RamDirectory final : public RamNode {
public:
    // Precondition: is_valid_name(name), or empty for a root.
    explicit RamDirectory(lib::StringView name) : RamNode(name) {}

    [[nodiscard]] NodeType type() const override { return NodeType::kDirectory; }
    [[nodiscard]] uint64_t size() const override { return m_count; }

    [[nodiscard]] Status read(uint64_t, lib::Span<char>, size_t& count) override {
        count = 0;
        return Status::kIsDirectory;
    }
    [[nodiscard]] Status write(uint64_t, lib::StringView, size_t& count) override {
        count = 0;
        return Status::kIsDirectory;
    }
    [[nodiscard]] Status truncate(uint64_t) override { return Status::kIsDirectory; }

    [[nodiscard]] Status lookup(lib::StringView name, Node*& out) override {
        for (RamNode* node = m_first; node != nullptr; node = node->m_next_sibling) {
            const int order = compare_names(node->name(), name);
            if (order == 0) {
                out = node;
                return Status::kOk;
            }
            if (order > 0) {
                break;  // sorted: it is not further on
            }
        }
        return Status::kNotFound;
    }

    [[nodiscard]] Status child_at(size_t index, Node*& out) override {
        RamNode* node = m_first;
        for (size_t i = 0; node != nullptr && i < index; ++i) {
            node = node->m_next_sibling;
        }
        if (node == nullptr) {
            return Status::kNotFound;
        }
        out = node;
        return Status::kOk;
    }

    [[nodiscard]] Status create(lib::StringView name, NodeType type, Node*& out) override {
        if (!is_valid_name(name)) {
            return name.size() > kMaxName ? Status::kNameTooLong : Status::kInvalidName;
        }
        Node* existing = nullptr;
        if (lookup(name, existing) == Status::kOk) {
            return Status::kExists;
        }
        RamNode* node = nullptr;
        if (type == NodeType::kFile) {
            node = heap::create<RamFile>(name);
        } else {
            node = heap::create<RamDirectory>(name);
        }
        if (node == nullptr) {
            return Status::kNoMemory;
        }
        link(node);
        if (type == NodeType::kFile) {
            ++totals.m_files;
        } else {
            ++totals.m_directories;
        }
        out = node;
        return Status::kOk;
    }

    // Unlinks the entry (ROADMAP 9.4). The node itself is not freed: ramfs
    // nodes live as long as the kernel, so a pointer someone still holds
    // stays valid (it no longer has a parent).
    [[nodiscard]] Status remove(lib::StringView name) override {
        RamNode* node = m_first;
        while (node != nullptr && compare_names(node->name(), name) < 0) {
            node = node->m_next_sibling;
        }
        if (node == nullptr || compare_names(node->name(), name) != 0) {
            return Status::kNotFound;
        }
        if (node->type() == NodeType::kDirectory) {
            if (static_cast<RamDirectory*>(node)->m_count != 0) {
                return Status::kNotEmpty;
            }
            --totals.m_directories;
        } else {
            static_cast<RamFile*>(node)->forget();
        }
        unlink(node);
        return Status::kOk;
    }

    // Moves an entry under a new name into `new_parent`, a ramfs directory
    // (ROADMAP 9.5). The node itself moves, so pointers to it stay valid.
    // The VFS has refused moves of a directory into itself already.
    [[nodiscard]] Status rename(lib::StringView name, Node& new_parent,
                                lib::StringView new_name) override {
        if (new_parent.file_system() != nullptr) {
            return Status::kCrossDevice;
        }
        if (new_parent.type() != NodeType::kDirectory) {
            return Status::kNotDirectory;
        }
        if (!is_valid_name(new_name)) {
            return new_name.size() > kMaxName ? Status::kNameTooLong : Status::kInvalidName;
        }
        Node* found = nullptr;
        if (const Status status = lookup(name, found); status != Status::kOk) {
            return status;
        }
        auto* const node = static_cast<RamNode*>(found);
        auto& target = static_cast<RamDirectory&>(new_parent);
        Node* existing = nullptr;
        if (target.lookup(new_name, existing) == Status::kOk) {
            return existing == node ? Status::kOk : Status::kExists;
        }
        unlink(node);
        node->set_name(new_name);
        target.link(node);
        return Status::kOk;
    }

private:
    // Puts `node` into the sorted list; its name is not taken.
    void link(RamNode* node) {
        RamNode* previous = nullptr;
        RamNode* next = m_first;
        while (next != nullptr && compare_names(next->name(), node->name()) < 0) {
            previous = next;
            next = next->m_next_sibling;
        }
        node->m_next_sibling = next;
        if (previous != nullptr) {
            previous->m_next_sibling = node;
        } else {
            m_first = node;
        }
        ++m_count;
    }

    // Takes `node`, one of the entries, out of the list.
    void unlink(RamNode* node) {
        RamNode** link_to = &m_first;
        while (*link_to != nullptr && *link_to != node) {
            link_to = &(*link_to)->m_next_sibling;
        }
        if (*link_to == node) {
            *link_to = node->m_next_sibling;
            node->m_next_sibling = nullptr;
            --m_count;
        }
    }

    RamNode* m_first = nullptr;  // sorted by name
    uint64_t m_count = 0;
};

}  // namespace

Node* create_root() {
    RamDirectory* const root = heap::create<RamDirectory>(lib::StringView{});
    if (root != nullptr) {
        ++totals.m_directories;
    }
    return root;
}

Stats stats() {
    return totals;
}

}  // namespace valk::fs::ramfs
