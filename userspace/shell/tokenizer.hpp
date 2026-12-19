#pragma once

// The shell's tokenizer (ROADMAP 5.2, 9.8): a command line into arguments. Pure
// logic, constexpr. The arguments are views into the line.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"

namespace valk::shell {

inline constexpr size_t kMaxArguments = 16;

// What a token is: a word, or one of the operators of ROADMAP 9.8.
enum class Token : uint8_t {
    kWord,
    kPipe,         // |
    kInput,        // <
    kOutput,       // >
    kAppend,       // >>
};

struct Arguments {
    lib::StringView m_items[kMaxArguments] = {};
    Token m_kinds[kMaxArguments] = {};
    size_t m_count = 0;

    [[nodiscard]] constexpr size_t size() const { return m_count; }
    [[nodiscard]] constexpr bool empty() const { return m_count == 0; }
    // Precondition: index < size().
    [[nodiscard]] constexpr lib::StringView operator[](size_t index) const {
        return m_items[index];
    }
    [[nodiscard]] constexpr Token kind(size_t index) const { return m_kinds[index]; }
    // Whether any token is an operator: the line needs redirection or a pipe.
    [[nodiscard]] constexpr bool has_operators() const {
        for (size_t i = 0; i < m_count; ++i) {
            if (m_kinds[i] != Token::kWord) {
                return true;
            }
        }
        return false;
    }
};

enum class TokenizeStatus : uint8_t {
    kOk,
    kTooManyArguments,
    kUnterminatedQuote,
};

namespace detail {

[[nodiscard]] constexpr bool is_operator_char(char c) {
    return c == '|' || c == '<' || c == '>';
}

}  // namespace detail

// Splits `line` at spaces and tabs. An argument that starts with a double
// quote runs to the next double quote, spaces included, and the quotes are
// not part of it: echo "a  b" has one argument, "a  b". No escapes. Outside
// quotes, `|`, `<`, `>` and `>>` are operators, with or without spaces around
// them: `ls>out` is three tokens. A quoted "|" is a word.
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
        Token kind = Token::kWord;
        if (line[i] == '"') {
            start = ++i;
            while (i < line.size() && line[i] != '"') {
                ++i;
            }
            if (i == line.size()) {
                return TokenizeStatus::kUnterminatedQuote;
            }
            end = i++;
        } else if (detail::is_operator_char(line[i])) {
            if (line[i] == '|') {
                kind = Token::kPipe;
            } else if (line[i] == '<') {
                kind = Token::kInput;
            } else if (i + 1 < line.size() && line[i + 1] == '>') {
                kind = Token::kAppend;
                ++i;
            } else {
                kind = Token::kOutput;
            }
            end = ++i;
        } else {
            while (i < line.size() && line[i] != ' ' && line[i] != '\t' &&
                   !detail::is_operator_char(line[i])) {
                ++i;
            }
            end = i;
        }
        out.m_kinds[out.m_count] = kind;
        out.m_items[out.m_count++] = line.substr(start, end - start);
    }
}

namespace detail {

constexpr bool tokenizes_to(lib::StringView line, size_t count, lib::StringView second) {
    Arguments args;
    return tokenize(line, args) == TokenizeStatus::kOk && args.size() == count &&
           (count < 2 || args[1] == second);
}

constexpr bool kinds_are(lib::StringView line, Token a, Token b, Token c) {
    Arguments args;
    return tokenize(line, args) == TokenizeStatus::kOk && args.size() >= 3 &&
           args.kind(0) == a && args.kind(1) == b && args.kind(2) == c;
}

static_assert(tokenizes_to("  ls   /etc  ", 2, "/etc"));
static_assert(tokenizes_to("echo \"a  b\" c", 3, "a  b"));
static_assert(tokenizes_to("", 0, ""));
static_assert(tokenizes_to("ls>out", 3, ">"));
static_assert(tokenizes_to("seq 5 | wc", 4, "5"));
static_assert(tokenizes_to("echo \"a|b\"", 2, "a|b"));
static_assert(kinds_are("ls >> log", Token::kWord, Token::kAppend, Token::kWord));
static_assert(kinds_are("a|b", Token::kWord, Token::kPipe, Token::kWord));
static_assert(kinds_are("wc<in", Token::kWord, Token::kInput, Token::kWord));
static_assert(kinds_are("echo \">\" x", Token::kWord, Token::kWord, Token::kWord));

}  // namespace detail

}  // namespace valk::shell
