#pragma once

// A reader of USTAR archives (POSIX.1-1988 tar), the initrd's format (ROADMAP
// 5.5, ARCHITECTURE.md §8). Pure logic, constexpr, bounds-checked: every
// field is read through the archive's Span.
//
// An archive is a sequence of 512-byte headers, each followed by the entry's
// data padded to 512 bytes, and ends with two zero blocks (or simply ends).
// The reader checks each header's magic and checksum, and gives regular files
// and directories; other entry types (links, devices, pax headers) are
// reported as kOther, to be skipped.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::fs::ustar {

inline constexpr size_t kBlockSize = 512;
// prefix (155) + '/' + name (100).
inline constexpr size_t kMaxPathLength = 256;

enum class EntryType : uint8_t {
    kFile,
    kDirectory,
    kOther,
};

struct Entry {
    char m_path[kMaxPathLength + 1] = {};
    size_t m_path_size = 0;
    EntryType m_type = EntryType::kOther;
    lib::Span<const char> m_data;  // a file's contents, inside the archive

    [[nodiscard]] constexpr lib::StringView path() const { return {m_path, m_path_size}; }
};

enum class Status : uint8_t {
    kOk,
    kEnd,          // no more entries: a zero block, or the end of the data
    kNotUstar,     // a header without the "ustar" magic
    kBadChecksum,
    kBadNumber,    // a size or checksum field that is not octal
    kTruncated,    // a header or data that runs past the archive
};

[[nodiscard]] constexpr lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kEnd:
        return "end of archive";
    case Status::kNotUstar:
        return "not a USTAR archive";
    case Status::kBadChecksum:
        return "header checksum mismatch";
    case Status::kBadNumber:
        return "malformed numeric field";
    case Status::kTruncated:
        return "archive truncated";
    }
    return "unknown status";
}

namespace detail {

constexpr size_t kNameOffset = 0;
constexpr size_t kNameSize = 100;
constexpr size_t kSizeOffset = 124;
constexpr size_t kSizeSize = 12;
constexpr size_t kChecksumOffset = 148;
constexpr size_t kChecksumSize = 8;
constexpr size_t kTypeOffset = 156;
constexpr size_t kMagicOffset = 257;
constexpr size_t kPrefixOffset = 345;
constexpr size_t kPrefixSize = 155;

// A NUL-padded text field: up to its first NUL.
[[nodiscard]] constexpr lib::StringView text_field(lib::Span<const char> header, size_t offset,
                                                   size_t size) {
    size_t length = 0;
    while (length < size && header[offset + length] != '\0') {
        ++length;
    }
    return {header.data() + offset, length};
}

// An octal number, optionally padded with leading spaces, ended by a NUL, a
// space or the field's end.
[[nodiscard]] constexpr bool octal_field(lib::Span<const char> header, size_t offset, size_t size,
                                         uint64_t& out) {
    size_t i = 0;
    while (i < size && header[offset + i] == ' ') {
        ++i;
    }
    uint64_t value = 0;
    size_t digits = 0;
    for (; i < size; ++i) {
        const char c = header[offset + i];
        if (c == '\0' || c == ' ') {
            break;
        }
        if (c < '0' || c > '7' || value > (UINT64_MAX >> 3)) {
            return false;
        }
        value = (value << 3) | static_cast<uint64_t>(c - '0');
        ++digits;
    }
    out = value;
    return digits > 0;
}

// The sum of the header's bytes, unsigned, with the checksum field as spaces.
[[nodiscard]] constexpr uint64_t checksum(lib::Span<const char> header) {
    uint64_t sum = 0;
    for (size_t i = 0; i < kBlockSize; ++i) {
        const bool in_field = i >= kChecksumOffset && i < kChecksumOffset + kChecksumSize;
        sum += in_field ? uint64_t{' '} : static_cast<unsigned char>(header[i]);
    }
    return sum;
}

[[nodiscard]] constexpr bool is_zero_block(lib::Span<const char> block) {
    for (const char c : block) {
        if (c != '\0') {
            return false;
        }
    }
    return true;
}

}  // namespace detail

class Reader {
public:
    constexpr explicit Reader(lib::Span<const char> archive) : m_archive(archive) {}

    // The next entry. After an error, every call returns that error again.
    [[nodiscard]] constexpr Status next(Entry& out) {
        if (m_error != Status::kOk) {
            return m_error;
        }
        const Status status = read_entry(out);
        if (status != Status::kOk) {
            m_error = status;
        }
        return status;
    }

private:
    [[nodiscard]] constexpr Status read_entry(Entry& out) {
        if (m_offset == m_archive.size()) {
            return Status::kEnd;
        }
        if (m_archive.size() - m_offset < kBlockSize) {
            return Status::kTruncated;
        }
        const lib::Span<const char> header = m_archive.subspan(m_offset, kBlockSize);
        if (detail::is_zero_block(header)) {
            return Status::kEnd;
        }
        if (!(detail::text_field(header, detail::kMagicOffset, 5) == "ustar")) {
            return Status::kNotUstar;
        }
        uint64_t stored_sum = 0;
        uint64_t size = 0;
        if (!detail::octal_field(header, detail::kChecksumOffset, detail::kChecksumSize,
                                 stored_sum) ||
            !detail::octal_field(header, detail::kSizeOffset, detail::kSizeSize, size)) {
            return Status::kBadNumber;
        }
        if (stored_sum != detail::checksum(header)) {
            return Status::kBadChecksum;
        }
        const size_t data_offset = m_offset + kBlockSize;
        if (size > m_archive.size() - data_offset) {
            return Status::kTruncated;
        }

        // The path: "prefix/name", or the name alone.
        const lib::StringView prefix =
            detail::text_field(header, detail::kPrefixOffset, detail::kPrefixSize);
        const lib::StringView name =
            detail::text_field(header, detail::kNameOffset, detail::kNameSize);
        out.m_path_size = 0;
        append(out, prefix);
        if (!prefix.empty()) {
            append(out, "/");
        }
        append(out, name);
        out.m_path[out.m_path_size] = '\0';

        switch (header[detail::kTypeOffset]) {
        case '0':
        case '\0':
            out.m_type = EntryType::kFile;
            break;
        case '5':
            out.m_type = EntryType::kDirectory;
            break;
        default:
            out.m_type = EntryType::kOther;
            break;
        }
        out.m_data = m_archive.subspan(data_offset, static_cast<size_t>(size));

        // The data is padded to whole blocks; the last padding may be missing.
        const uint64_t padded = (size + kBlockSize - 1) & ~uint64_t{kBlockSize - 1};
        const uint64_t left = m_archive.size() - data_offset;
        m_offset = data_offset + static_cast<size_t>(padded < left ? padded : left);
        return Status::kOk;
    }

    static constexpr void append(Entry& out, lib::StringView text) {
        for (size_t i = 0; i < text.size() && out.m_path_size < kMaxPathLength; ++i) {
            out.m_path[out.m_path_size++] = text[i];
        }
    }

    lib::Span<const char> m_archive;
    size_t m_offset = 0;
    Status m_error = Status::kOk;
};

}  // namespace valk::fs::ustar
