#pragma once

// The virtual file system (ROADMAP 5.5, ARCHITECTURE.md §8): one root mount,
// path lookup over the nodes of node.hpp. Paths must be normalized
// (path.hpp): absolute, no "." or "..". Callers resolve relative paths first.
//
// Not synchronized: the system services call it with interrupts off, which
// on one CPU keeps threads out of each other's way.

#include "fs/node.hpp"
#include "lib/string_view.hpp"

namespace valk::fs {

// Makes `root`, a directory, the root of every path. Once.
void mount_root(Node& root);

[[nodiscard]] bool mounted();

// The node at `path`.
[[nodiscard]] Status lookup(lib::StringView path, Node*& out);

// A new, empty file or directory at `path`; its parent must exist.
[[nodiscard]] Status create(lib::StringView path, NodeType type, Node*& out);

// The directory at `path`, creating it and every missing parent ("mkdir -p").
[[nodiscard]] Status make_directories(lib::StringView path, Node*& out);

}  // namespace valk::fs
