// Compile-time tests for include/lib/format.hpp (ROADMAP 1.5, 2.1). Compiled,
// never linked or run, with the i686 and the x86_64 flags (make check-i686,
// make check-x86_64).

#include <stddef.h>
#include <stdint.h>

#include "lib/format.hpp"

namespace {

using valk::lib::check_format;
using valk::lib::format_arg_kind;
using valk::lib::format_dec;
using valk::lib::format_hex;
using valk::lib::FormatArg;
using valk::lib::FormatArgKind;
using valk::lib::FormatError;
using valk::lib::FormatString;
using valk::lib::HexCase;
using valk::lib::kMaxDecDigits;
using valk::lib::kMaxHexDigits;
using valk::lib::Span;
using valk::lib::StringView;

constexpr bool hex_is(uint64_t value, size_t min_digits, StringView expected) {
    char buffer[kMaxHexDigits]{};
    return format_hex(value, min_digits, buffer) == expected;
}

constexpr bool dec_is(uint64_t value, StringView expected) {
    char buffer[kMaxDecDigits]{};
    return format_dec(value, buffer) == expected;
}

// ---- Hexadecimal ----------------------------------------------------------------

static_assert(hex_is(0, 1, "0"));
static_assert(hex_is(0, 0, "0"));  // always at least one digit
static_assert(hex_is(0xF, 1, "F"));
static_assert(hex_is(0x10, 1, "10"));
static_assert(hex_is(0xABCDEF, 1, "ABCDEF"));  // uppercase
static_assert(hex_is(0x36D76289, 8, "36D76289"));
static_assert(hex_is(0x106690, 8, "00106690"));  // zero-padded
static_assert(hex_is(0xABCDEF, 2, "ABCDEF"));  // min_digits never truncates
static_assert(hex_is(0xFFFF'FFFF, 8, "FFFFFFFF"));
static_assert(hex_is(0x1'0000'0000, 8, "100000000"));  // above 32 bits
static_assert(hex_is(UINT64_MAX, 1, "FFFFFFFFFFFFFFFF"));
static_assert(hex_is(0, 16, "0000000000000000"));
static_assert(hex_is(1, 40, "0000000000000001"));  // min_digits capped at 16

// ---- Decimal -------------------------------------------------------------------

static_assert(dec_is(0, "0"));
static_assert(dec_is(7, "7"));
static_assert(dec_is(9, "9"));
static_assert(dec_is(10, "10"));
static_assert(dec_is(100, "100"));
static_assert(dec_is(4294967295, "4294967295"));  // UINT32_MAX
static_assert(dec_is(4294967296, "4294967296"));  // above 32 bits
static_assert(dec_is(UINT64_MAX, "18446744073709551615"));

// ---- The view lies inside the caller's buffer, right-aligned -----------------------

constexpr bool right_aligned_in_buffer() {
    char buffer[24]{};
    const StringView dec = format_dec(123, buffer);
    if (dec.data() != buffer + 21 || dec.end() != buffer + 24) {
        return false;
    }
    char hex_buffer[16]{};
    const StringView hex = format_hex(UINT64_MAX, 1, hex_buffer);
    return hex.data() == hex_buffer && hex.size() == 16;
}
static_assert(right_aligned_in_buffer());

constexpr bool lower_hex_is(uint64_t value, StringView expected) {
    char buffer[kMaxHexDigits]{};
    return format_hex(value, 1, buffer, HexCase::kLower) == expected;
}
static_assert(lower_hex_is(0xABCDEF, "abcdef"));
static_assert(lower_hex_is(UINT64_MAX, "ffffffffffffffff"));

// ---- Argument kinds (ROADMAP 2.1) ---------------------------------------------------

static_assert(format_arg_kind<char>() == FormatArgKind::kChar);
static_assert(format_arg_kind<signed char>() == FormatArgKind::kSigned);
static_assert(format_arg_kind<int>() == FormatArgKind::kSigned);
static_assert(format_arg_kind<int64_t>() == FormatArgKind::kSigned);
static_assert(format_arg_kind<uint8_t>() == FormatArgKind::kUnsigned);
static_assert(format_arg_kind<size_t>() == FormatArgKind::kUnsigned);
static_assert(format_arg_kind<uint64_t>() == FormatArgKind::kUnsigned);
static_assert(format_arg_kind<uintptr_t>() == FormatArgKind::kUnsigned);
static_assert(format_arg_kind<const char*>() == FormatArgKind::kString);
static_assert(format_arg_kind<char[4]>() == FormatArgKind::kString);  // a string literal
static_assert(format_arg_kind<StringView>() == FormatArgKind::kString);
static_assert(format_arg_kind<void*>() == FormatArgKind::kPointer);
static_assert(format_arg_kind<const uint16_t*>() == FormatArgKind::kPointer);

// ---- Format-string checks ---------------------------------------------------------------

constexpr FormatError check(StringView format) {
    return check_format(format, {});
}

constexpr FormatError check(StringView format, FormatArgKind kind) {
    const FormatArgKind kinds[] = {kind};
    return check_format(format, kinds);
}

static_assert(check("") == FormatError::kNone);
static_assert(check("plain text, 100%%") == FormatError::kNone);
static_assert(check("%d", FormatArgKind::kSigned) == FormatError::kNone);
static_assert(check("%x", FormatArgKind::kSigned) == FormatError::kNone);  // the value, signed
static_assert(check("%u", FormatArgKind::kUnsigned) == FormatError::kNone);
static_assert(check("%-080s", FormatArgKind::kString) == FormatError::kNone);  // width limit
static_assert(check("%d") == FormatError::kTooFewArguments);
static_assert(check("text", FormatArgKind::kSigned) == FormatError::kTooManyArguments);
static_assert(check("%s", FormatArgKind::kSigned) == FormatError::kArgumentMismatch);
static_assert(check("%d", FormatArgKind::kChar) == FormatError::kArgumentMismatch);
static_assert(check("%c", FormatArgKind::kUnsigned) == FormatError::kArgumentMismatch);
static_assert(check("%p", FormatArgKind::kUnsigned) == FormatError::kArgumentMismatch);
static_assert(check("%ld", FormatArgKind::kSigned) == FormatError::kUnknownConversion);
static_assert(check("%q") == FormatError::kUnknownConversion);
static_assert(check("%") == FormatError::kIncompleteSpec);
static_assert(check("%08") == FormatError::kIncompleteSpec);
static_assert(check("%81d", FormatArgKind::kSigned) == FormatError::kWidthTooLarge);
static_assert(check("%99999999999999999999999d", FormatArgKind::kSigned) ==
              FormatError::kWidthTooLarge);  // no overflow

// ---- Formatting ------------------------------------------------------------------------

// Collects the formatter's output.
class TextOut {
public:
    constexpr void operator()(StringView piece) {
        for (const char c : piece) {
            if (m_size < sizeof(m_text)) {
                m_text[m_size++] = c;
            }
        }
    }
    [[nodiscard]] constexpr StringView view() const { return StringView{m_text, m_size}; }

private:
    char m_text[128]{};
    size_t m_size = 0;
};

// Through the checked front end, as the log uses it.
template <typename... Args>
constexpr bool formats_as(StringView expected, FormatString<Args...> format, const Args&... args) {
    TextOut out;
    if constexpr (sizeof...(Args) == 0) {
        valk::lib::format_to(out, format.view(), {});
    } else {
        const FormatArg packed[] = {valk::lib::make_format_arg(args)...};
        valk::lib::format_to(out, format.view(), packed);
    }
    return out.view() == expected;
}

// Unchecked format strings and arguments built by hand.
constexpr bool raw_formats_as(StringView expected, StringView format,
                              Span<const FormatArg> args) {
    TextOut out;
    valk::lib::format_to(out, format, args);
    return out.view() == expected;
}

static_assert(formats_as("", ""));
static_assert(formats_as("no conversions", "no conversions"));
static_assert(formats_as("100%", "100%%"));
static_assert(formats_as("%d", "%%d"));

// Integers: the value, never reinterpreted.
static_assert(formats_as("42", "%d", 42));
static_assert(formats_as("-42", "%d", -42));
static_assert(formats_as("-1", "%u", -1));
static_assert(formats_as("7", "%i", uint8_t{7}));
static_assert(formats_as("-9223372036854775808", "%d", INT64_MIN));
static_assert(formats_as("18446744073709551615", "%u", UINT64_MAX));
static_assert(formats_as("abcdef ABCDEF", "%x %X", 0xABCDEFu, 0xABCDEFu));
static_assert(formats_as("-ff", "%x", -255));
static_assert(formats_as("0x00106690", "0x%08X", 0x106690u));
static_assert(formats_as("0x100000000", "0x%08X", uint64_t{0x1'0000'0000}));  // no truncation
static_assert(formats_as("80x25", "%ux%u", size_t{80}, size_t{25}));

// Width and flags.
static_assert(formats_as("   42", "%5d", 42));
static_assert(formats_as("42   |", "%-5d|", 42));
static_assert(formats_as("-0042", "%05d", -42));
static_assert(formats_as("-42  |", "%-05d|", -42));  // '-' wins over '0'
static_assert(formats_as("12345", "%3d", 12345));    // a width never truncates
static_assert(formats_as("  A", "%3c", 'A'));
static_assert(formats_as("  abc", "%05s", "abc"));  // '0' pads numbers only
static_assert(formats_as("abc  |", "%-5s|", "abc"));

// Characters and strings.
static_assert(formats_as("A", "%c", 'A'));
static_assert(formats_as("abc", "%s", "abc"));
static_assert(formats_as("ab", "%s", StringView{"abc", 2}));
static_assert(formats_as("", "%s", StringView{}));
static_assert(formats_as("cpu: long mode present", "cpu: long mode %s",
                         static_cast<const char*>("present")));
static_assert(formats_as("[x=1, y=-2, s=hi]", "[x=%d, y=%d, s=%s]", 1, -2, "hi"));

// %p, with an address given as an integer: casting a pointer is not constexpr.
constexpr FormatArg kVgaPointer[] = {FormatArg::pointer(0xB8000)};
static_assert(raw_formats_as(sizeof(uintptr_t) == 8 ? "0x00000000000B8000" : "0x000B8000",
                             "%p", kVgaPointer));

// Unchecked strings: every bad conversion becomes the marker, and formatting goes on.
constexpr FormatArg kOneInt[] = {FormatArg::signed_integer(5)};
static_assert(raw_formats_as("a<?>b", "a%qb", {}));
static_assert(raw_formats_as("a<?>", "a%", {}));
static_assert(raw_formats_as("<?>", "%d", {}));
static_assert(raw_formats_as("<?> <?>", "%s %d", kOneInt));  // a mismatch uses up its argument
static_assert(raw_formats_as("5 <?>", "%d %d", kOneInt));
static_assert(raw_formats_as("5", "%d", kOneInt));

}  // namespace
