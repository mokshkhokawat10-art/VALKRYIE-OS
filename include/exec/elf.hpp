#pragma once

// ELF64 executables (ROADMAP 8.6, ARCHITECTURE.md §9): the parser and checker
// behind the ELF loader (exec/loader.hpp). Pure logic, constexpr, bounds-
// checked: every field is read from the file's bytes through a Span, little-
// endian, so nothing here depends on the host's alignment or pointer width.
//
// What is accepted (System V gABI and the x86-64 psABI): ELFCLASS64,
// ELFDATA2LSB, EV_CURRENT, OS ABI System V, ET_EXEC (static, position-
// dependent), EM_X86_64. Nothing else: no ET_DYN (PIE or shared objects), no
// PT_INTERP or PT_DYNAMIC (dynamic linking), no PT_TLS. Section headers are
// never read.
//
// parse() checks the whole file before anything is allocated, and gives the
// loader its plan: the PT_LOAD segments with their page ranges. A segment must
// lie inside the limits the loader gives (the user region below the stack's
// guard), must not be writable and executable at once, must keep p_filesz <=
// p_memsz with its file bytes inside the file, must follow the gABI's
// alignment rule, and must not share a page with another segment, so that
// every page has exactly one segment's permissions. A PT_LOAD with p_memsz 0
// (and p_filesz 0) loads nothing and is skipped. The entry point must lie in
// an executable segment.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::exec::elf {

// ---- The format (gABI 4+, x86-64 psABI) ----------------------------------------

inline constexpr size_t kIdentSize = 16;
inline constexpr uint8_t kMagic0 = 0x7F;  // e_ident[EI_MAG0..3] = "\x7F" "ELF"
inline constexpr uint8_t kMagic1 = 'E';
inline constexpr uint8_t kMagic2 = 'L';
inline constexpr uint8_t kMagic3 = 'F';
inline constexpr size_t kIdentClass = 4;       // EI_CLASS
inline constexpr size_t kIdentData = 5;        // EI_DATA
inline constexpr size_t kIdentVersion = 6;     // EI_VERSION
inline constexpr size_t kIdentOsAbi = 7;       // EI_OSABI
inline constexpr uint8_t kClass64 = 2;         // ELFCLASS64
inline constexpr uint8_t kDataLittle = 1;      // ELFDATA2LSB
inline constexpr uint8_t kVersionCurrent = 1;  // EV_CURRENT
inline constexpr uint8_t kOsAbiSystemV = 0;    // ELFOSABI_NONE

inline constexpr uint16_t kTypeRelocatable = 1;  // ET_REL
inline constexpr uint16_t kTypeExecutable = 2;   // ET_EXEC
inline constexpr uint16_t kTypeShared = 3;       // ET_DYN: PIE or shared object
inline constexpr uint16_t kMachineX86_64 = 62;   // EM_X86_64

// The ELF header's fields, at their offsets in an ELF64 file.
inline constexpr size_t kHeaderSize = 64;
inline constexpr size_t kOffType = 16;       // e_type, 2 bytes
inline constexpr size_t kOffMachine = 18;    // e_machine, 2
inline constexpr size_t kOffVersion = 20;    // e_version, 4
inline constexpr size_t kOffEntry = 24;      // e_entry, 8
inline constexpr size_t kOffPhoff = 32;      // e_phoff, 8
inline constexpr size_t kOffEhsize = 52;     // e_ehsize, 2
inline constexpr size_t kOffPhentsize = 54;  // e_phentsize, 2
inline constexpr size_t kOffPhnum = 56;      // e_phnum, 2

// A program header's fields, at their offsets in its 56-byte entry.
inline constexpr size_t kProgramHeaderSize = 56;
inline constexpr size_t kOffPType = 0;    // p_type, 4
inline constexpr size_t kOffPFlags = 4;   // p_flags, 4
inline constexpr size_t kOffPOffset = 8;  // p_offset, 8
inline constexpr size_t kOffPVaddr = 16;  // p_vaddr, 8
inline constexpr size_t kOffPFilesz = 32; // p_filesz, 8
inline constexpr size_t kOffPMemsz = 40;  // p_memsz, 8
inline constexpr size_t kOffPAlign = 48;  // p_align, 8

// Segment types.
inline constexpr uint32_t kSegmentNull = 0;     // PT_NULL
inline constexpr uint32_t kSegmentLoad = 1;     // PT_LOAD
inline constexpr uint32_t kSegmentDynamic = 2;  // PT_DYNAMIC
inline constexpr uint32_t kSegmentInterp = 3;   // PT_INTERP
inline constexpr uint32_t kSegmentNote = 4;     // PT_NOTE
inline constexpr uint32_t kSegmentShlib = 5;    // PT_SHLIB (reserved)
inline constexpr uint32_t kSegmentPhdr = 6;     // PT_PHDR
inline constexpr uint32_t kSegmentTls = 7;      // PT_TLS
inline constexpr uint32_t kSegmentGnuStack = 0x6474'E551;  // PT_GNU_STACK

// Segment permissions (p_flags).
inline constexpr uint32_t kFlagExecute = 1;  // PF_X
inline constexpr uint32_t kFlagWrite = 2;    // PF_W
inline constexpr uint32_t kFlagRead = 4;     // PF_R

// ---- What the loader accepts -------------------------------------------------------

inline constexpr uint64_t kPageSize = 4096;
inline constexpr size_t kMaxProgramHeaders = 16;
inline constexpr size_t kMaxLoadSegments = 8;

// Where segments may go and how much they may take, from the loader.
struct Limits {
    uint64_t m_base = 0;       // the lowest address a segment may use; page-aligned
    uint64_t m_end = 0;        // the end, exclusive, of the region; page-aligned
    uint64_t m_max_pages = 0;  // all segments together, in pages
};

// A checked PT_LOAD segment.
struct Segment {
    uint64_t m_vaddr = 0;   // where its first byte goes
    uint64_t m_memsz = 0;   // its size in memory; > 0
    uint64_t m_offset = 0;  // where its file bytes start in the file
    uint64_t m_filesz = 0;  // how many bytes come from the file; the rest is zero
    uint32_t m_flags = 0;   // kFlagRead, kFlagWrite, kFlagExecute

    // The pages it covers: [page_start(), page_end()).
    [[nodiscard]] constexpr uint64_t page_start() const { return m_vaddr & ~(kPageSize - 1); }
    [[nodiscard]] constexpr uint64_t page_end() const {
        return (m_vaddr + m_memsz + kPageSize - 1) & ~(kPageSize - 1);
    }
    [[nodiscard]] constexpr bool writable() const { return (m_flags & kFlagWrite) != 0; }
    [[nodiscard]] constexpr bool executable() const { return (m_flags & kFlagExecute) != 0; }
};

// The loader's plan for one executable.
struct Image {
    uint64_t m_entry = 0;
    Segment m_segments[kMaxLoadSegments];  // ascending, no two sharing a page
    size_t m_segment_count = 0;
    uint64_t m_pages = 0;  // pages the segments cover, together
};

enum class Status : uint8_t {
    kOk,
    kTooSmall,            // shorter than an ELF header
    kNotElf,              // no "\x7F" "ELF" magic
    kNot64Bit,            // EI_CLASS other than ELFCLASS64
    kNotLittleEndian,     // EI_DATA other than ELFDATA2LSB
    kBadVersion,          // EI_VERSION or e_version other than EV_CURRENT
    kUnsupportedAbi,      // EI_OSABI other than System V
    kNotExecutable,       // e_type other than ET_EXEC: relocatable, PIE or shared, core
    kWrongMachine,        // e_machine other than x86-64
    kBadHeaderSize,       // e_ehsize or e_phentsize not the ELF64 sizes
    kBadProgramHeaders,   // e_phnum 0 or above kMaxProgramHeaders, or the table outside the file
    kDynamic,             // PT_INTERP or PT_DYNAMIC: needs dynamic linking
    kUnsupportedSegment,  // PT_TLS or PT_SHLIB
    kExecutableStack,     // PT_GNU_STACK asks for an executable stack
    kNoLoadSegment,       // nothing to load
    kTooManySegments,     // more than kMaxLoadSegments PT_LOAD segments with a size
    kBadSegmentSize,      // p_filesz > p_memsz, or its file bytes run past the file
    kBadAlignment,        // p_align not 0, 1 or a power of two, or p_vaddr != p_offset mod p_align
    kBadAddress,          // a segment outside the limits (kernel half, null page, the stack area)
    kWritableExecutable,  // a segment both writable and executable
    kOverlap,             // segments not ascending, or two sharing a page
    kImageTooLarge,       // more pages than the limits allow
    kBadEntry,            // the entry point is not in an executable segment
};

[[nodiscard]] constexpr lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kTooSmall:
        return "shorter than an ELF header";
    case Status::kNotElf:
        return "not an ELF file";
    case Status::kNot64Bit:
        return "not ELF64";
    case Status::kNotLittleEndian:
        return "not little-endian";
    case Status::kBadVersion:
        return "unknown ELF version";
    case Status::kUnsupportedAbi:
        return "OS ABI not System V";
    case Status::kNotExecutable:
        return "not an ET_EXEC executable";
    case Status::kWrongMachine:
        return "not an x86-64 file";
    case Status::kBadHeaderSize:
        return "wrong ELF64 header or program-header size";
    case Status::kBadProgramHeaders:
        return "program-header table missing, too large or outside the file";
    case Status::kDynamic:
        return "needs dynamic linking";
    case Status::kUnsupportedSegment:
        return "unsupported segment type (TLS or SHLIB)";
    case Status::kExecutableStack:
        return "asks for an executable stack";
    case Status::kNoLoadSegment:
        return "no loadable segment";
    case Status::kTooManySegments:
        return "too many loadable segments";
    case Status::kBadSegmentSize:
        return "segment file size above its memory size, or outside the file";
    case Status::kBadAlignment:
        return "invalid segment alignment";
    case Status::kBadAddress:
        return "segment outside the user region";
    case Status::kWritableExecutable:
        return "segment both writable and executable";
    case Status::kOverlap:
        return "segments overlap or are out of order";
    case Status::kImageTooLarge:
        return "image too large";
    case Status::kBadEntry:
        return "entry point not in an executable segment";
    }
    return "unknown status";
}

namespace detail {

// Little-endian fields; the caller has checked that they lie in `bytes`.
[[nodiscard]] constexpr uint64_t read_le(lib::Span<const uint8_t> bytes, size_t offset,
                                         size_t size) {
    uint64_t value = 0;
    for (size_t i = size; i > 0; --i) {
        value = (value << 8) | bytes[offset + i - 1];
    }
    return value;
}

[[nodiscard]] constexpr uint16_t read_u16(lib::Span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint16_t>(read_le(bytes, offset, 2));
}

[[nodiscard]] constexpr uint32_t read_u32(lib::Span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint32_t>(read_le(bytes, offset, 4));
}

[[nodiscard]] constexpr uint64_t read_u64(lib::Span<const uint8_t> bytes, size_t offset) {
    return read_le(bytes, offset, 8);
}

[[nodiscard]] constexpr bool is_power_of_two(uint64_t value) {
    return value != 0 && (value & (value - 1)) == 0;
}

// The ELF header's identification and fixed fields.
[[nodiscard]] constexpr Status check_header(lib::Span<const uint8_t> file) {
    if (file.size() < kHeaderSize) {
        return Status::kTooSmall;
    }
    if (file[0] != kMagic0 || file[1] != kMagic1 || file[2] != kMagic2 || file[3] != kMagic3) {
        return Status::kNotElf;
    }
    if (file[kIdentClass] != kClass64) {
        return Status::kNot64Bit;
    }
    if (file[kIdentData] != kDataLittle) {
        return Status::kNotLittleEndian;
    }
    if (file[kIdentVersion] != kVersionCurrent || read_u32(file, kOffVersion) != kVersionCurrent) {
        return Status::kBadVersion;
    }
    if (file[kIdentOsAbi] != kOsAbiSystemV) {
        return Status::kUnsupportedAbi;
    }
    if (read_u16(file, kOffType) != kTypeExecutable) {
        return Status::kNotExecutable;
    }
    if (read_u16(file, kOffMachine) != kMachineX86_64) {
        return Status::kWrongMachine;
    }
    if (read_u16(file, kOffEhsize) != kHeaderSize ||
        read_u16(file, kOffPhentsize) != kProgramHeaderSize) {
        return Status::kBadHeaderSize;
    }
    const uint64_t count = read_u16(file, kOffPhnum);
    const uint64_t table = read_u64(file, kOffPhoff);
    const uint64_t table_size = count * kProgramHeaderSize;  // at most 65535 * 56
    if (count == 0 || count > kMaxProgramHeaders || table > file.size() ||
        table_size > file.size() - table) {
        return Status::kBadProgramHeaders;
    }
    return Status::kOk;
}

// One PT_LOAD entry, on its own: sizes, file range, alignment, address range
// and permissions.
[[nodiscard]] constexpr Status check_load(const Segment& segment, uint64_t align,
                                          uint64_t file_size, const Limits& limits) {
    if (segment.m_filesz > segment.m_memsz || segment.m_filesz > file_size ||
        segment.m_offset > file_size - segment.m_filesz) {
        return Status::kBadSegmentSize;
    }
    if (align > 1 && (!is_power_of_two(align) ||
                      (segment.m_vaddr & (align - 1)) != (segment.m_offset & (align - 1)))) {
        return Status::kBadAlignment;
    }
    if (segment.m_vaddr < limits.m_base || segment.m_vaddr > limits.m_end ||
        segment.m_memsz > limits.m_end - segment.m_vaddr) {
        return Status::kBadAddress;
    }
    if (segment.writable() && segment.executable()) {
        return Status::kWritableExecutable;
    }
    return Status::kOk;
}

}  // namespace detail

// Checks `file` as a whole and fills `out` with the plan to load it. Nothing
// in `out` is meaningful unless the result is kOk. Limits must be page-aligned
// with m_base < m_end.
[[nodiscard]] constexpr Status parse(lib::Span<const uint8_t> file, const Limits& limits,
                                     Image& out) {
    out = Image{};
    if (const Status status = detail::check_header(file); status != Status::kOk) {
        return status;
    }
    const uint64_t count = detail::read_u16(file, kOffPhnum);
    const uint64_t table = detail::read_u64(file, kOffPhoff);
    for (uint64_t i = 0; i < count; ++i) {
        const lib::Span<const uint8_t> entry =
            file.subspan(static_cast<size_t>(table + i * kProgramHeaderSize), kProgramHeaderSize);
        const uint32_t type = detail::read_u32(entry, kOffPType);
        const uint32_t flags = detail::read_u32(entry, kOffPFlags);
        switch (type) {
        case kSegmentLoad:
            break;
        case kSegmentInterp:
        case kSegmentDynamic:
            return Status::kDynamic;
        case kSegmentTls:
        case kSegmentShlib:
            return Status::kUnsupportedSegment;
        case kSegmentGnuStack:
            if ((flags & kFlagExecute) != 0) {
                return Status::kExecutableStack;
            }
            continue;
        default:
            continue;  // PT_NULL, PT_NOTE, PT_PHDR and the like: nothing to load
        }
        Segment segment;
        segment.m_vaddr = detail::read_u64(entry, kOffPVaddr);
        segment.m_memsz = detail::read_u64(entry, kOffPMemsz);
        segment.m_offset = detail::read_u64(entry, kOffPOffset);
        segment.m_filesz = detail::read_u64(entry, kOffPFilesz);
        segment.m_flags = flags & (kFlagRead | kFlagWrite | kFlagExecute);
        if (segment.m_memsz == 0) {
            // Occupies no memory and loads nothing, wherever it claims to be:
            // GNU ld emits one for a PHDRS segment whose sections are all
            // empty (address 0). Consistent only without file bytes.
            if (segment.m_filesz != 0) {
                return Status::kBadSegmentSize;
            }
            continue;
        }
        const uint64_t align = detail::read_u64(entry, kOffPAlign);
        if (const Status status = detail::check_load(segment, align, file.size(), limits);
            status != Status::kOk) {
            return status;
        }
        if (out.m_segment_count == kMaxLoadSegments) {
            return Status::kTooManySegments;
        }
        // The gABI lists PT_LOAD entries by ascending p_vaddr. Requiring that,
        // and a page of its own for each, makes overlap impossible.
        if (out.m_segment_count > 0 &&
            segment.page_start() < out.m_segments[out.m_segment_count - 1].page_end()) {
            return Status::kOverlap;
        }
        out.m_pages += (segment.page_end() - segment.page_start()) / kPageSize;
        if (out.m_pages > limits.m_max_pages) {
            return Status::kImageTooLarge;
        }
        out.m_segments[out.m_segment_count++] = segment;
    }
    if (out.m_segment_count == 0) {
        return Status::kNoLoadSegment;
    }
    out.m_entry = detail::read_u64(file, kOffEntry);
    for (size_t i = 0; i < out.m_segment_count; ++i) {
        const Segment& segment = out.m_segments[i];
        if (segment.executable() && out.m_entry >= segment.m_vaddr &&
            out.m_entry - segment.m_vaddr < segment.m_memsz) {
            return Status::kOk;
        }
    }
    return Status::kBadEntry;
}

}  // namespace valk::exec::elf
