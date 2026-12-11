#pragma once

// Text formatting without a hosted runtime. Everything here is constexpr, so
// tests/compile/ checks it in both modes.
// - format_hex(), format_dec(): one integer as digits, written right-aligned
//   into an array the caller owns, whose size is part of its type, so nothing
//   can be written past its end (ROADMAP 1.5).
// - format_to(): a printf-style format string with type-erased arguments
//   (FormatArg), written piece by piece to an output callable (ROADMAP 2.1).
// - FormatString: a format string checked at compile time against the types
//   of its arguments. The kernel log takes these (core/log.hpp).
//
// Conversion specification: %[flags][width]conversion
//   flags   '-' left-aligns in the field; '0' pads a number with zeros after its
//           sign or "0x" (ignored for c and s, and when '-' is given)
//   width   decimal, at most kMaxFormatWidth: the minimum field size
//   d i u   integer in decimal
//   x X     integer in hexadecimal, lower or upper case, without a prefix
//   c       char
//   s       string: StringView, const char* or a string literal
//   p       pointer: "0x" and every hexadecimal digit of a uintptr_t, upper case
//   %%      a '%' character
// There are no length modifiers: each argument carries its own type. An integer
// is printed as its value and never reinterpreted, so d, i and u are synonyms,
// and a negative value has a '-' sign in every base.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::lib {

// ---- Integers as digits --------------------------------------------------------

inline constexpr size_t kMaxHexDigits = 16;  // FFFFFFFFFFFFFFFF
inline constexpr size_t kMaxDecDigits = 20;  // 18446744073709551615

enum class HexCase : uint8_t { kUpper, kLower };

// Hexadecimal without a prefix, zero-padded to at least min_digits digits (at
// most kMaxHexDigits). Zero is "0".
template <size_t N>
[[nodiscard]] constexpr StringView format_hex(uint64_t value, size_t min_digits,
                                              char (&buffer)[N],
                                              HexCase letters = HexCase::kUpper) {
    static_assert(N >= kMaxHexDigits, "format_hex: the buffer must hold 16 digits");
    const char* const digits =
        letters == HexCase::kUpper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (min_digits > kMaxHexDigits) {
        min_digits = kMaxHexDigits;
    }
    size_t pos = N;
    size_t count = 0;
    do {
        buffer[--pos] = digits[value & 0xF];
        value >>= 4;
        ++count;
    } while (value != 0 || count < min_digits);
    return StringView{buffer + pos, N - pos};
}

// Decimal. Division by the constant 10 compiles inline on i686: no libgcc
// helper (checked 2026-12-06).
template <size_t N>
[[nodiscard]] constexpr StringView format_dec(uint64_t value, char (&buffer)[N]) {
    static_assert(N >= kMaxDecDigits, "format_dec: the buffer must hold 20 digits");
    size_t pos = N;
    do {
        buffer[--pos] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value != 0);
    return StringView{buffer + pos, N - pos};
}

// ---- Format arguments --------------------------------------------------------------

// Bounds of one format call. kMaxFormatArgs keeps the argument array that the
// caller builds on its stack small (8 x 24 bytes on x86_64; CLAUDE.md allows
// 512); kMaxFormatWidth is one VGA text row.
inline constexpr size_t kMaxFormatArgs = 8;
inline constexpr size_t kMaxFormatWidth = 80;

// Digits of a %p conversion: every digit of a pointer-sized value.
inline constexpr size_t kPointerDigits = sizeof(uintptr_t) * 2;

enum class FormatArgKind : uint8_t {
    kSigned,
    kUnsigned,
    kChar,
    kString,
    kPointer,
};

// One argument, with its type reduced to a FormatArgKind: the non-template
// formatter works on an array of these. A string is a view, so the text must
// outlive the format call, as a function argument does.
class FormatArg {
public:
    constexpr FormatArg() = default;  // the empty string

    [[nodiscard]] static constexpr FormatArg signed_integer(int64_t value) {
        return FormatArg{FormatArgKind::kSigned, static_cast<uint64_t>(value), nullptr};
    }
    [[nodiscard]] static constexpr FormatArg unsigned_integer(uint64_t value) {
        return FormatArg{FormatArgKind::kUnsigned, value, nullptr};
    }
    [[nodiscard]] static constexpr FormatArg character(char c) {
        return FormatArg{FormatArgKind::kChar, static_cast<uint8_t>(c), nullptr};
    }
    [[nodiscard]] static constexpr FormatArg string(StringView text) {
        return FormatArg{FormatArgKind::kString, text.size(), text.data()};
    }
    [[nodiscard]] static constexpr FormatArg pointer(uintptr_t address) {
        return FormatArg{FormatArgKind::kPointer, address, nullptr};
    }

    [[nodiscard]] constexpr FormatArgKind kind() const { return m_kind; }

    // kSigned below zero.
    [[nodiscard]] constexpr bool is_negative() const {
        return m_kind == FormatArgKind::kSigned && (m_value >> 63) != 0;
    }
    // Integers: the absolute value, exact for INT64_MIN too. kPointer: the address.
    [[nodiscard]] constexpr uint64_t magnitude() const {
        return is_negative() ? ~m_value + 1 : m_value;
    }
    [[nodiscard]] constexpr char as_char() const { return static_cast<char>(m_value); }
    [[nodiscard]] constexpr StringView as_string() const {
        return StringView{m_text, static_cast<size_t>(m_value)};
    }

private:
    constexpr FormatArg(FormatArgKind kind, uint64_t value, const char* text)
        : m_text(text), m_value(value), m_kind(kind) {}

    const char* m_text = nullptr;  // kString: the characters; m_value is their count
    uint64_t m_value = 0;          // kSigned: two's complement; kChar: the byte
    FormatArgKind m_kind = FormatArgKind::kString;
};

namespace detail {

// The integer types by name, without <type_traits> (CLAUDE.md). char is a
// character, not an integer; signed char and unsigned char are integers.
template <typename T>
inline constexpr bool kIsSignedInteger = __is_same(T, signed char) || __is_same(T, short) ||
                                         __is_same(T, int) || __is_same(T, long) ||
                                         __is_same(T, long long);
template <typename T>
inline constexpr bool kIsUnsignedInteger =
    __is_same(T, unsigned char) || __is_same(T, unsigned short) || __is_same(T, unsigned int) ||
    __is_same(T, unsigned long) || __is_same(T, unsigned long long);

template <typename T>
inline constexpr bool kIsPointer = false;
template <typename T>
inline constexpr bool kIsPointer<T*> = true;

template <typename T>
inline constexpr bool kDependentFalse = false;

template <typename T>
struct TypeIdentity {
    using Type = T;
};

}  // namespace detail

// The kind an argument of type T formats as. Any other type, bool and enums
// included, stops the compile here.
template <typename T>
[[nodiscard]] consteval FormatArgKind format_arg_kind() {
    if constexpr (__is_same(T, char)) {
        return FormatArgKind::kChar;
    } else if constexpr (detail::kIsSignedInteger<T>) {
        return FormatArgKind::kSigned;
    } else if constexpr (detail::kIsUnsignedInteger<T>) {
        return FormatArgKind::kUnsigned;
    } else if constexpr (__is_convertible(const T&, StringView)) {
        return FormatArgKind::kString;
    } else if constexpr (detail::kIsPointer<T>) {
        return FormatArgKind::kPointer;
    } else {
        static_assert(detail::kDependentFalse<T>,
                      "format: this argument type cannot be formatted (integers, char, "
                      "strings and pointers can; convert bool and enums first)");
        return FormatArgKind::kString;
    }
}

template <typename T>
[[nodiscard]] constexpr FormatArg make_format_arg(const T& value) {
    constexpr FormatArgKind kind = format_arg_kind<T>();
    if constexpr (kind == FormatArgKind::kChar) {
        return FormatArg::character(value);
    } else if constexpr (kind == FormatArgKind::kSigned) {
        return FormatArg::signed_integer(static_cast<int64_t>(value));
    } else if constexpr (kind == FormatArgKind::kUnsigned) {
        return FormatArg::unsigned_integer(static_cast<uint64_t>(value));
    } else if constexpr (kind == FormatArgKind::kString) {
        return FormatArg::string(StringView{value});
    } else {
        // A pointer to an integer, not the reverse, so allowed outside the
        // memory module (CLAUDE.md rule 6). Not constexpr: %p is runtime only.
        return FormatArg::pointer(reinterpret_cast<uintptr_t>(value));
    }
}

// ---- Format strings ----------------------------------------------------------------

enum class FormatError : uint8_t {
    kNone,
    kIncompleteSpec,     // the string ends inside a conversion specification
    kUnknownConversion,  // a conversion not listed at the top (length modifiers included)
    kWidthTooLarge,      // a field width above kMaxFormatWidth
    kTooFewArguments,    // more conversions than arguments
    kTooManyArguments,   // more arguments than conversions
    kArgumentMismatch,   // an argument of a kind its conversion does not take
};

struct FormatSpec {
    bool m_left_align = false;
    bool m_zero_pad = false;
    size_t m_width = 0;
    char m_conversion = '\0';
};

// One parsed specification, and the position just past it.
struct ParsedFormatSpec {
    FormatSpec m_spec{};
    size_t m_end = 0;
    FormatError m_error = FormatError::kNone;
};

[[nodiscard]] constexpr bool is_format_conversion(char c) {
    switch (c) {
    case 'd': case 'i': case 'u': case 'x': case 'X': case 'c': case 's': case 'p': case '%':
        return true;
    default:
        return false;
    }
}

// Whether `conversion` takes an argument of `kind`.
[[nodiscard]] constexpr bool format_accepts(char conversion, FormatArgKind kind) {
    switch (conversion) {
    case 'd': case 'i': case 'u': case 'x': case 'X':
        return kind == FormatArgKind::kSigned || kind == FormatArgKind::kUnsigned;
    case 'c':
        return kind == FormatArgKind::kChar;
    case 's':
        return kind == FormatArgKind::kString;
    case 'p':
        return kind == FormatArgKind::kPointer;
    default:
        return false;
    }
}

// Parses the specification that starts at format[start], just after its '%'.
[[nodiscard]] constexpr ParsedFormatSpec parse_format_spec(StringView format, size_t start) {
    ParsedFormatSpec parsed;
    FormatSpec& spec = parsed.m_spec;
    size_t pos = start;
    for (; pos < format.size(); ++pos) {
        if (format[pos] == '-') {
            spec.m_left_align = true;
        } else if (format[pos] == '0') {
            spec.m_zero_pad = true;
        } else {
            break;
        }
    }
    for (; pos < format.size() && format[pos] >= '0' && format[pos] <= '9'; ++pos) {
        // Stops growing past the limit, so a long digit string cannot overflow.
        if (spec.m_width <= kMaxFormatWidth) {
            spec.m_width = spec.m_width * 10 + static_cast<size_t>(format[pos] - '0');
        }
    }
    if (pos == format.size()) {
        parsed.m_end = pos;
        parsed.m_error = FormatError::kIncompleteSpec;
        return parsed;
    }
    spec.m_conversion = format[pos];
    parsed.m_end = pos + 1;
    if (!is_format_conversion(spec.m_conversion)) {
        parsed.m_error = FormatError::kUnknownConversion;
    } else if (spec.m_width > kMaxFormatWidth) {
        parsed.m_error = FormatError::kWidthTooLarge;
    }
    return parsed;
}

// Checks `format` against the kinds of its arguments, in order.
[[nodiscard]] constexpr FormatError check_format(StringView format,
                                                 Span<const FormatArgKind> kinds) {
    size_t next = 0;
    size_t pos = 0;
    while (pos < format.size()) {
        if (format[pos] != '%') {
            ++pos;
            continue;
        }
        const ParsedFormatSpec parsed = parse_format_spec(format, pos + 1);
        if (parsed.m_error != FormatError::kNone) {
            return parsed.m_error;
        }
        pos = parsed.m_end;
        if (parsed.m_spec.m_conversion == '%') {
            continue;
        }
        if (next == kinds.size()) {
            return FormatError::kTooFewArguments;
        }
        if (!format_accepts(parsed.m_spec.m_conversion, kinds[next])) {
            return FormatError::kArgumentMismatch;
        }
        ++next;
    }
    return next == kinds.size() ? FormatError::kNone : FormatError::kTooManyArguments;
}

// ---- The formatter -----------------------------------------------------------------

// Written instead of a conversion that cannot be formatted. Only a format string
// that was not checked at compile time can get here.
inline constexpr StringView kFormatErrorMarker = "<?>";

namespace detail {

template <typename Out>
constexpr void emit(Out& out, StringView text) {
    if (!text.empty()) {
        out(text);
    }
}

template <typename Out>
constexpr void emit_fill(Out& out, char fill, size_t count) {
    const StringView chunk = fill == '0' ? "0000000000000000" : "                ";
    while (count > 0) {
        const size_t n = count < chunk.size() ? count : chunk.size();
        out(chunk.substr(0, n));
        count -= n;
    }
}

// `prefix` (a sign or "0x") and `body`, padded to the field width.
template <typename Out>
constexpr void emit_field(Out& out, const FormatSpec& spec, StringView prefix, StringView body,
                          bool numeric) {
    const size_t length = prefix.size() + body.size();
    const size_t padding = spec.m_width > length ? spec.m_width - length : 0;
    if (spec.m_left_align) {
        emit(out, prefix);
        emit(out, body);
        emit_fill(out, ' ', padding);
    } else if (spec.m_zero_pad && numeric) {
        emit(out, prefix);
        emit_fill(out, '0', padding);
        emit(out, body);
    } else {
        emit_fill(out, ' ', padding);
        emit(out, prefix);
        emit(out, body);
    }
}

// Precondition: format_accepts(spec.m_conversion, arg.kind()).
template <typename Out>
constexpr void emit_argument(Out& out, const FormatSpec& spec, const FormatArg& arg) {
    char digits[kMaxDecDigits]{};  // also holds kMaxHexDigits
    const StringView sign = arg.is_negative() ? "-" : "";
    switch (spec.m_conversion) {
    case 'c': {
        const char c = arg.as_char();
        emit_field(out, spec, {}, StringView{&c, 1}, false);
        return;
    }
    case 's':
        emit_field(out, spec, {}, arg.as_string(), false);
        return;
    case 'p':
        emit_field(out, spec, "0x", format_hex(arg.magnitude(), kPointerDigits, digits), true);
        return;
    case 'x':
        emit_field(out, spec, sign, format_hex(arg.magnitude(), 1, digits, HexCase::kLower),
                   true);
        return;
    case 'X':
        emit_field(out, spec, sign, format_hex(arg.magnitude(), 1, digits), true);
        return;
    default:  // d, i, u
        emit_field(out, spec, sign, format_dec(arg.magnitude(), digits), true);
        return;
    }
}

}  // namespace detail

// Formats `format` with `args` and hands the text to `out`, a callable taking a
// StringView, in pieces: literal runs, padding and converted arguments. Never
// fails: a malformed specification, a missing argument or one of the wrong kind
// is written as kFormatErrorMarker, and extra arguments are ignored.
template <typename Out>
constexpr void format_to(Out& out, StringView format, Span<const FormatArg> args) {
    size_t next = 0;
    size_t literal = 0;  // start of the literal run not yet written
    size_t pos = 0;
    while (pos < format.size()) {
        if (format[pos] != '%') {
            ++pos;
            continue;
        }
        detail::emit(out, format.substr(literal, pos - literal));
        const ParsedFormatSpec parsed = parse_format_spec(format, pos + 1);
        pos = parsed.m_end;
        literal = pos;
        const char conversion = parsed.m_spec.m_conversion;
        if (parsed.m_error != FormatError::kNone) {
            out(kFormatErrorMarker);
        } else if (conversion == '%') {
            out(StringView{"%"});
        } else if (next < args.size() && format_accepts(conversion, args[next].kind())) {
            detail::emit_argument(out, parsed.m_spec, args[next++]);
        } else {
            out(kFormatErrorMarker);
            ++next;
        }
    }
    detail::emit(out, format.substr(literal, pos - literal));
}

namespace detail {

// Declared, never defined, and not constexpr. The compile-time check of a
// format string calls the one that names its error: the compiler then stops,
// and its message shows the name.
void format_string_ends_inside_a_conversion();
void format_string_has_an_unknown_conversion();
void format_string_field_width_is_too_large();
void format_string_has_more_conversions_than_arguments();
void format_string_has_more_arguments_than_conversions();
void format_string_argument_type_does_not_match_its_conversion();

consteval void report_format_error(FormatError error) {
    switch (error) {
    case FormatError::kNone:
        return;
    case FormatError::kIncompleteSpec:
        format_string_ends_inside_a_conversion();
        return;
    case FormatError::kUnknownConversion:
        format_string_has_an_unknown_conversion();
        return;
    case FormatError::kWidthTooLarge:
        format_string_field_width_is_too_large();
        return;
    case FormatError::kTooFewArguments:
        format_string_has_more_conversions_than_arguments();
        return;
    case FormatError::kTooManyArguments:
        format_string_has_more_arguments_than_conversions();
        return;
    case FormatError::kArgumentMismatch:
        format_string_argument_type_does_not_match_its_conversion();
        return;
    }
}

}  // namespace detail

// A format string for arguments of types Args, checked when it is built, at
// compile time: a malformed specification, a wrong argument count or an
// argument type that its conversion does not take is a compile error. Use
// FormatString<Args...>, below, in parameter lists.
template <typename... Args>
class BasicFormatString {
public:
    static_assert(sizeof...(Args) <= kMaxFormatArgs, "format: too many arguments");

    // Implicit, so a string literal can be passed wherever a format string is
    // expected. The text must be a constant expression.
    consteval BasicFormatString(const char* text) : m_text(text) { check(); }
    consteval BasicFormatString(StringView text) : m_text(text) { check(); }

    [[nodiscard]] constexpr StringView view() const { return m_text; }

private:
    consteval void check() const {
        // One spare element, because an array cannot be empty.
        const FormatArgKind kinds[sizeof...(Args) + 1] = {format_arg_kind<Args>()...,
                                                         FormatArgKind::kString};
        detail::report_format_error(
            check_format(m_text, Span<const FormatArgKind>{kinds, sizeof...(Args)}));
    }

    StringView m_text;
};

// The parameter type of a format string. TypeIdentity keeps Args from being
// deduced from the string: they come from the arguments that follow it.
template <typename... Args>
using FormatString = BasicFormatString<typename detail::TypeIdentity<Args>::Type...>;

}  // namespace valk::lib
