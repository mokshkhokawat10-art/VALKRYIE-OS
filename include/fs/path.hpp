#pragma once

// Paths of the VFS (ROADMAP 5.5, ARCHITECTURE.md §8): components, names, and
// normalization. Pure logic, constexpr.
//
// A normalized path is absolute, has no "." or ".." component, no repeated
// and no trailing slash: "/", "/etc", "/etc/motd". The VFS takes only those;
// normalize() makes one from a path relative to a current directory.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"

namespace valk::fs {

inline constexpr size_t kMaxName = 63;
inline constexpr size_t kMaxPath = 255;

// The components of a path, left to right: "/a//b/" gives "a" then "b".
class PathComponents {
public:
    constexpr explicit PathComponents(lib::StringView path) : m_path(path) {}

    [[nodiscard]] constexpr bool next(lib::StringView& out) {
        while (m_position < m_path.size() && m_path[m_position] == '/') {
            ++m_position;
        }
        if (m_position == m_path.size()) {
            return false;
        }
        const size_t start = m_position;
        while (m_position < m_path.size() && m_path[m_position] != '/') {
            ++m_position;
        }
        out = m_path.substr(start, m_position - start);
        return true;
    }

private:
    lib::StringView m_path;
    size_t m_position = 0;
};

// A name a directory entry may have: 1 to kMaxName characters, printable,
// no '/', and neither "." nor "..".
[[nodiscard]] constexpr bool is_valid_name(lib::StringView name) {
    if (name.empty() || name.size() > kMaxName || name == "." || name == "..") {
        return false;
    }
    for (const char c : name) {
        if (c == '/' || c < 0x20 || c > 0x7E) {
            return false;
        }
    }
    return true;
}

// Byte-wise order of names, for sorted directories: < 0, 0 or > 0.
[[nodiscard]] constexpr int compare_names(lib::StringView a, lib::StringView b) {
    const size_t common = a.size() < b.size() ? a.size() : b.size();
    for (size_t i = 0; i < common; ++i) {
        const auto ca = static_cast<unsigned char>(a[i]);
        const auto cb = static_cast<unsigned char>(b[i]);
        if (ca != cb) {
            return ca < cb ? -1 : 1;
        }
    }
    return a.size() == b.size() ? 0 : (a.size() < b.size() ? -1 : 1);
}

enum class PathStatus : uint8_t {
    kOk,
    kEmpty,        // no path at all
    kNameTooLong,  // a component beyond kMaxName
    kTooLong,      // the result beyond kMaxPath
};

namespace detail {

// Applies the components of `path` to the normalized path in out[0, length).
template <size_t N>
constexpr PathStatus apply(lib::StringView path, char (&out)[N], size_t& length) {
    PathComponents parts{path};
    lib::StringView name;
    while (parts.next(name)) {
        if (name == ".") {
            continue;
        }
        if (name == "..") {
            // Back to the last '/', but never above the root.
            while (length > 1 && out[length - 1] != '/') {
                --length;
            }
            if (length > 1) {
                --length;
            }
            continue;
        }
        if (name.size() > kMaxName) {
            return PathStatus::kNameTooLong;
        }
        const size_t separator = length > 1 ? 1 : 0;
        if (length + separator + name.size() > kMaxPath || length + separator + name.size() >= N) {
            return PathStatus::kTooLong;
        }
        if (separator != 0) {
            out[length++] = '/';
        }
        for (const char c : name) {
            out[length++] = c;
        }
    }
    return PathStatus::kOk;
}

}  // namespace detail

// `path` resolved against `base`, a directory's absolute path, and normalized
// into out[0, length). An absolute `path` ignores `base`. ".." stops at the
// root, as in Unix. A NUL follows the path in `out`.
template <size_t N>
constexpr PathStatus normalize(lib::StringView base, lib::StringView path, char (&out)[N],
                               size_t& length) {
    static_assert(N > kMaxPath, "room for the longest path and a NUL");
    if (path.empty()) {
        return PathStatus::kEmpty;
    }
    size_t size = 1;
    out[0] = '/';
    if (path[0] != '/') {
        if (const PathStatus status = detail::apply(base, out, size); status != PathStatus::kOk) {
            return status;
        }
    }
    if (const PathStatus status = detail::apply(path, out, size); status != PathStatus::kOk) {
        return status;
    }
    out[size] = '\0';
    length = size;
    return PathStatus::kOk;
}

// Splits a normalized path into its parent directory and its last name:
// "/a/b" gives "/a" and "b", "/a" gives "/" and "a". False for "/".
[[nodiscard]] constexpr bool split_parent(lib::StringView path, lib::StringView& parent,
                                          lib::StringView& name) {
    size_t slash = path.size();
    while (slash > 0 && path[slash - 1] != '/') {
        --slash;
    }
    if (slash == 0 || slash == path.size()) {
        return false;
    }
    name = path.substr(slash, path.size() - slash);
    parent = slash == 1 ? path.substr(0, 1) : path.substr(0, slash - 1);
    return true;
}

namespace detail {

constexpr bool normalizes_to(lib::StringView base, lib::StringView path, lib::StringView expected) {
    char out[kMaxPath + 1] = {};
    size_t length = 0;
    return normalize(base, path, out, length) == PathStatus::kOk &&
           lib::StringView{out, length} == expected;
}

static_assert(normalizes_to("/", "etc//motd/", "/etc/motd"));
static_assert(normalizes_to("/etc", "../bin/./ls", "/bin/ls"));
static_assert(normalizes_to("/a/b", "../../../..", "/"));
static_assert(normalizes_to("/a", "/x/y/..", "/x"));

}  // namespace detail

}  // namespace valk::fs
