#pragma once

// The shell's tokenizer (ROADMAP 5.2): a command line into arguments. Pure
// logic, constexpr. The arguments are views into the line.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"

namespace valk::shell {

inline constexpr size_t kMaxArguments = 16;

struct Arguments {
    lib::StringView m_items[kMaxArguments] = {};
    size_t m_count = 0;

    [[nodiscard]] constexpr size_t size() const { return m_count; }
    [[nodiscard]] constexpr bool empty() const { return m_count == 0; }
    // Precondition: index < size().
    [[nodiscard]] constexpr lib::StringView operator[](size_t index) const {
        return m_items[index];
    }
};

enum class TokenizeStatus : uint8_t {
    kOk,
    kTooManyArguments,
    kUnterminatedQuote,
};

// Splits `line` at spaces and tabs. An argument that starts with a double
// quote runs to the next double quote, spaces included, and the quotes are
// not part of it: echo "a  b" has one argument, "a  b". No escapes.
[[nodiscard]] constexpr TokenizeStatus tokenize(lib::StringView line, Arguments& out) {
    out.m_count = 0;
    size_t i = 0;
    for (;;) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
            ++i;
        }
        if (i == line.size()) {
            return TokenizeStatus::kOk;
        }
        if (out.m_count == kMaxArguments) {
            return TokenizeStatus::kTooManyArguments;
        }
        size_t start = i;
        size_t end = i;
        if (line[i] == '"') {
            start = ++i;
            while (i < line.size() && line[i] != '"') {
                ++i;
            }
            if (i == line.size()) {
                return TokenizeStatus::kUnterminatedQuote;
            }
            end = i++;
        } else {
            while (i < line.size() && line[i] != ' ' && line[i] != '\t') {
                ++i;
            }
            end = i;
        }
        out.m_items[out.m_count++] = line.substr(start, end - start);
    }
}

namespace detail {

constexpr bool tokenizes_to(lib::StringView line, size_t count, lib::StringView second) {
    Arguments args;
    return tokenize(line, args) == TokenizeStatus::kOk && args.size() == count &&
           (count < 2 || args[1] == second);
}

static_assert(tokenizes_to("  ls   /etc  ", 2, "/etc"));
static_assert(tokenizes_to("echo \"a  b\" c", 3, "a  b"));
static_assert(tokenizes_to("", 0, ""));

}  // namespace detail

}  // namespace valk::shell
