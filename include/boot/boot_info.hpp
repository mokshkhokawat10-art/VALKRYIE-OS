#pragma once

// Boot information from the Multiboot2 loader (ARCHITECTURE.md §3): the memory
// map, the command line, the boot loader's name, the framebuffer and the
// modules. Two layers:
// - parse(): a constexpr parser over the bytes of the structure. It reads
//   through a bounds-carrying span, byte by byte, so a malformed structure
//   gives an error status and never a read outside it.
// - init() and info(): the kernel side. init() maps the structure with
//   phys_to_virt() and parses it once; info() hands the result to the rest of
//   the kernel (the PMM, ROADMAP 4.1; the framebuffer console, 3.2).
//
// Strings and the memory map are views into the structure, not copies: it must
// stay intact while they are used. info().phys_address() and size() give its
// range, which the PMM reserves.

#include <stddef.h>
#include <stdint.h>

#include "boot/multiboot2.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "memory/address.hpp"

namespace valk::boot {

// ---- Parsed information ------------------------------------------------------------

// Memory map entry types (Multiboot2 specification §3.6.8). Any other value
// is reserved memory too.
enum class MemoryType : uint32_t {
    kAvailable = 1,
    kReserved = 2,
    kAcpiReclaimable = 3,
    kAcpiNvs = 4,  // must be preserved across hibernation
    kBadRam = 5,
};

// The name of a listed type; empty for any other value.
[[nodiscard]] constexpr lib::StringView memory_type_name(MemoryType type) {
    switch (type) {
    case MemoryType::kAvailable:
        return "available";
    case MemoryType::kReserved:
        return "reserved";
    case MemoryType::kAcpiReclaimable:
        return "ACPI reclaimable";
    case MemoryType::kAcpiNvs:
        return "ACPI NVS";
    case MemoryType::kBadRam:
        return "bad RAM";
    }
    return "";
}

struct MemoryRegion {
    mm::PhysAddr m_base;
    uint64_t m_length = 0;
    MemoryType m_type = MemoryType::kReserved;

    // The first address past the region. Wraps, like PhysAddr, for a region
    // that ends at 2^64.
    [[nodiscard]] constexpr mm::PhysAddr end() const { return m_base + m_length; }
    // Free RAM. Every other type is reserved, whatever its name.
    [[nodiscard]] constexpr bool available() const { return m_type == MemoryType::kAvailable; }
};

namespace detail {

// Little-endian loads. Precondition: the bytes are inside `bytes`.
[[nodiscard]] constexpr uint8_t load_u8(lib::Span<const char> bytes, size_t offset) {
    return static_cast<uint8_t>(bytes[offset]);
}

[[nodiscard]] constexpr uint32_t load_u32(lib::Span<const char> bytes, size_t offset) {
    return static_cast<uint32_t>(load_u8(bytes, offset)) |
           static_cast<uint32_t>(load_u8(bytes, offset + 1)) << 8 |
           static_cast<uint32_t>(load_u8(bytes, offset + 2)) << 16 |
           static_cast<uint32_t>(load_u8(bytes, offset + 3)) << 24;
}

[[nodiscard]] constexpr uint64_t load_u64(lib::Span<const char> bytes, size_t offset) {
    return static_cast<uint64_t>(load_u32(bytes, offset)) |
           static_cast<uint64_t>(load_u32(bytes, offset + 4)) << 32;
}

}  // namespace detail

// The entries of a memory map tag, in the loader's order (usually ascending,
// not guaranteed). Regions may overlap; the PMM treats an address as free only
// if no reserved region covers it. Iterable:
//   for (const MemoryRegion region : info().memory_map()) { ... }
class MemoryMap {
public:
    constexpr MemoryMap() = default;

    // `entries`: the bytes after the tag's fields; `entry_size`: at least
    // mb2::kMmapMinEntrySize. A trailing partial entry is ignored.
    constexpr MemoryMap(lib::Span<const char> entries, size_t entry_size)
        : m_entries(entries),
          m_entry_size(entry_size),
          m_count(entry_size >= mb2::kMmapMinEntrySize ? entries.size() / entry_size : 0) {}

    [[nodiscard]] constexpr size_t size() const { return m_count; }
    [[nodiscard]] constexpr bool empty() const { return m_count == 0; }

    // Precondition: index < size().
    [[nodiscard]] constexpr MemoryRegion operator[](size_t index) const {
        const size_t at = index * m_entry_size;
        return MemoryRegion{
            mm::PhysAddr{detail::load_u64(m_entries, at + mb2::kMmapEntryBaseOffset)},
            detail::load_u64(m_entries, at + mb2::kMmapEntryLengthOffset),
            static_cast<MemoryType>(detail::load_u32(m_entries, at + mb2::kMmapEntryTypeOffset)),
        };
    }

    class Iterator {
    public:
        constexpr Iterator(const MemoryMap& map, size_t index) : m_map(&map), m_index(index) {}

        [[nodiscard]] constexpr MemoryRegion operator*() const { return (*m_map)[m_index]; }
        constexpr Iterator& operator++() {
            ++m_index;
            return *this;
        }
        friend constexpr bool operator==(const Iterator&, const Iterator&) = default;

    private:
        const MemoryMap* m_map;
        size_t m_index;
    };

    [[nodiscard]] constexpr Iterator begin() const { return Iterator{*this, 0}; }
    [[nodiscard]] constexpr Iterator end() const { return Iterator{*this, m_count}; }

    // The sum of the lengths of the available regions (overlaps counted twice).
    [[nodiscard]] constexpr uint64_t available_bytes() const {
        uint64_t total = 0;
        for (const MemoryRegion region : *this) {
            if (region.available()) {
                total += region.m_length;
            }
        }
        return total;
    }

    // The end of the highest available region: the extent a frame allocator
    // must cover. Address 0 if there is none.
    [[nodiscard]] constexpr mm::PhysAddr available_end() const {
        mm::PhysAddr highest{0};
        for (const MemoryRegion region : *this) {
            if (region.available() && region.end() > highest) {
                highest = region.end();
            }
        }
        return highest;
    }

private:
    lib::Span<const char> m_entries;
    size_t m_entry_size = 0;
    size_t m_count = 0;
};

// A module that the loader placed in memory (GRUB's `module2`), with its
// command line.
struct Module {
    mm::PhysAddr m_start;
    mm::PhysAddr m_end;  // first byte past the module
    lib::StringView m_command_line;
};

inline constexpr size_t kMaxModules = 8;

// The firmware that started the boot loader (ROADMAP 7.6). GRUB for UEFI
// passes an EFI system table tag (and an EFI memory map); GRUB for BIOS does not.
enum class Firmware : uint8_t {
    kBios,
    kUefi,
};

[[nodiscard]] constexpr lib::StringView firmware_name(Firmware firmware) {
    return firmware == Firmware::kUefi ? "UEFI" : "BIOS";
}

enum class FramebufferType : uint8_t {
    kIndexed = 0,  // palette colours
    kRgb = 1,      // direct colour: see the colour fields
    kEgaText = 2,  // a text mode: width and height in characters
};

// One colour component of an RGB pixel: its lowest bit and its width in bits.
struct ColorField {
    uint8_t m_position = 0;
    uint8_t m_size = 0;
};

struct FramebufferInfo {
    mm::PhysAddr m_address;
    uint32_t m_pitch = 0;   // bytes per row
    uint32_t m_width = 0;   // pixels, or characters for kEgaText
    uint32_t m_height = 0;
    uint8_t m_bpp = 0;      // bits per pixel
    FramebufferType m_type = FramebufferType::kRgb;
    ColorField m_red;       // kRgb only
    ColorField m_green;
    ColorField m_blue;
};

enum class ParseStatus : uint8_t {
    kOk,
    kMisaligned,          // the structure is not 8-byte aligned
    kNotMapped,           // not inside the kernel's mapping of physical memory
    kBadTotalSize,        // total_size too small, above mb2::kMaxInfoSize, or past the bytes given
    kBadTagSize,          // a tag smaller than its header, or running past total_size
    kMissingEndTag,       // the tags end without an end tag
    kTagTooShort,         // a known tag too small for its fields
    kBadMemoryMapEntry,   // a memory map entry size below 24 or not a multiple of 8
    kUnterminatedString,  // a string without its NUL inside its tag
    kBadModuleRange,      // a module that ends before it starts
};

[[nodiscard]] constexpr lib::StringView status_name(ParseStatus status) {
    switch (status) {
    case ParseStatus::kOk:
        return "ok";
    case ParseStatus::kMisaligned:
        return "not 8-byte aligned";
    case ParseStatus::kNotMapped:
        return "outside the mapped physical memory";
    case ParseStatus::kBadTotalSize:
        return "bad total size";
    case ParseStatus::kBadTagSize:
        return "a tag has a bad size";
    case ParseStatus::kMissingEndTag:
        return "no end tag";
    case ParseStatus::kTagTooShort:
        return "a tag is too short for its fields";
    case ParseStatus::kBadMemoryMapEntry:
        return "bad memory map entry size";
    case ParseStatus::kUnterminatedString:
        return "a string has no terminating NUL";
    case ParseStatus::kBadModuleRange:
        return "a module ends before it starts";
    }
    return "unknown error";
}

class BootInfo;

[[nodiscard]] constexpr ParseStatus parse(lib::Span<const char> info, mm::PhysAddr phys,
                                          BootInfo& out);

// What the loader reported. Every part is optional: a missing tag reads as
// empty (strings, memory map, modules) or as has_...() false.
class BootInfo {
public:
    constexpr BootInfo() = default;

    BootInfo(const BootInfo&) = delete;
    BootInfo& operator=(const BootInfo&) = delete;

    // The structure itself: physical address and total_size.
    [[nodiscard]] constexpr mm::PhysAddr phys_address() const { return m_phys; }
    [[nodiscard]] constexpr size_t size() const { return m_size; }

    [[nodiscard]] constexpr lib::StringView command_line() const { return m_command_line; }
    [[nodiscard]] constexpr lib::StringView bootloader_name() const { return m_bootloader_name; }

    [[nodiscard]] constexpr bool has_memory_map() const { return m_has_memory_map; }
    [[nodiscard]] constexpr const MemoryMap& memory_map() const { return m_memory_map; }

    // Basic memory information: RAM below 1 MiB, and from 1 MiB to the first
    // hole, in KiB. Superseded by the memory map; kept for a cross-check.
    [[nodiscard]] constexpr bool has_basic_memory() const { return m_has_basic_memory; }
    [[nodiscard]] constexpr uint32_t mem_lower_kib() const { return m_mem_lower_kib; }
    [[nodiscard]] constexpr uint32_t mem_upper_kib() const { return m_mem_upper_kib; }

    [[nodiscard]] constexpr bool has_framebuffer() const { return m_has_framebuffer; }
    [[nodiscard]] constexpr const FramebufferInfo& framebuffer() const { return m_framebuffer; }

    // The first kMaxModules modules; modules_dropped() counts the rest.
    [[nodiscard]] constexpr lib::Span<const Module> modules() const {
        return lib::Span<const Module>{m_modules, m_module_count};
    }
    [[nodiscard]] constexpr size_t modules_dropped() const { return m_modules_dropped; }

    // BIOS unless the loader passed an EFI tag; the EFI system table's
    // physical address (0 if none). Nothing uses the table yet.
    [[nodiscard]] constexpr Firmware firmware() const { return m_firmware; }
    [[nodiscard]] constexpr mm::PhysAddr efi_system_table() const { return m_efi_system_table; }

    // The copy of the ACPI RSDP the loader passed (ROADMAP 10.5): tag 15's
    // (ACPI 2.0 and later) if there is one, else tag 14's; empty without
    // either. The bytes are the tag's, unchecked: acpi::init() validates them.
    [[nodiscard]] constexpr lib::Span<const char> acpi_rsdp() const { return m_acpi_rsdp; }
    [[nodiscard]] constexpr bool acpi_rsdp_is_new() const { return m_acpi_rsdp_new; }

    // Tags before the end tag, and how many of them the parser does not read
    // (types it does not use or does not know).
    [[nodiscard]] constexpr size_t tag_count() const { return m_tag_count; }
    [[nodiscard]] constexpr size_t unused_tag_count() const { return m_unused_tag_count; }

private:
    friend constexpr ParseStatus parse(lib::Span<const char> info, mm::PhysAddr phys,
                                       BootInfo& out);

    // Field by field: a BootInfo is too large to build as a temporary on the stack.
    constexpr void reset() {
        m_phys = mm::PhysAddr{};
        m_size = 0;
        m_command_line = {};
        m_bootloader_name = {};
        m_has_memory_map = false;
        m_memory_map = MemoryMap{};
        m_has_basic_memory = false;
        m_mem_lower_kib = 0;
        m_mem_upper_kib = 0;
        m_has_framebuffer = false;
        m_framebuffer = FramebufferInfo{};
        m_module_count = 0;
        m_modules_dropped = 0;
        m_firmware = Firmware::kBios;
        m_efi_system_table = mm::PhysAddr{};
        m_acpi_rsdp = {};
        m_acpi_rsdp_new = false;
        m_tag_count = 0;
        m_unused_tag_count = 0;
    }

    mm::PhysAddr m_phys;
    size_t m_size = 0;
    lib::StringView m_command_line;
    lib::StringView m_bootloader_name;
    bool m_has_memory_map = false;
    MemoryMap m_memory_map;
    bool m_has_basic_memory = false;
    uint32_t m_mem_lower_kib = 0;
    uint32_t m_mem_upper_kib = 0;
    bool m_has_framebuffer = false;
    FramebufferInfo m_framebuffer;
    Module m_modules[kMaxModules] = {};
    size_t m_module_count = 0;
    size_t m_modules_dropped = 0;
    Firmware m_firmware = Firmware::kBios;
    mm::PhysAddr m_efi_system_table;
    lib::Span<const char> m_acpi_rsdp;
    bool m_acpi_rsdp_new = false;
    size_t m_tag_count = 0;
    size_t m_unused_tag_count = 0;
};

// ---- The parser ----------------------------------------------------------------------

namespace detail {

// The NUL-terminated string at `offset` in `tag`, without its NUL.
[[nodiscard]] constexpr ParseStatus read_string(lib::Span<const char> tag, size_t offset,
                                                lib::StringView& out) {
    for (size_t i = offset; i < tag.size(); ++i) {
        if (tag[i] == '\0') {
            out = lib::StringView{tag.data() + offset, i - offset};
            return ParseStatus::kOk;
        }
    }
    return ParseStatus::kUnterminatedString;
}

[[nodiscard]] constexpr ParseStatus read_module(lib::Span<const char> tag, Module& out) {
    if (tag.size() < mb2::kModuleStringOffset) {
        return ParseStatus::kTagTooShort;
    }
    out.m_start = mm::PhysAddr{load_u32(tag, mb2::kModuleStartOffset)};
    out.m_end = mm::PhysAddr{load_u32(tag, mb2::kModuleEndOffset)};
    if (out.m_end < out.m_start) {
        return ParseStatus::kBadModuleRange;
    }
    return read_string(tag, mb2::kModuleStringOffset, out.m_command_line);
}

[[nodiscard]] constexpr ParseStatus read_memory_map(lib::Span<const char> tag, MemoryMap& out) {
    if (tag.size() < mb2::kMmapEntriesOffset) {
        return ParseStatus::kTagTooShort;
    }
    const uint32_t entry_size = load_u32(tag, mb2::kMmapEntrySizeOffset);
    // A power-of-two mask, not %: no 64-bit division (CLAUDE.md).
    if (entry_size < mb2::kMmapMinEntrySize || (entry_size & (mb2::kInfoAlignment - 1)) != 0) {
        return ParseStatus::kBadMemoryMapEntry;
    }
    out = MemoryMap{tag.subspan(mb2::kMmapEntriesOffset, tag.size() - mb2::kMmapEntriesOffset),
                    entry_size};
    return ParseStatus::kOk;
}

[[nodiscard]] constexpr ParseStatus read_framebuffer(lib::Span<const char> tag,
                                                     FramebufferInfo& out) {
    if (tag.size() < mb2::kFbCommonSize) {
        return ParseStatus::kTagTooShort;
    }
    out = FramebufferInfo{};
    out.m_address = mm::PhysAddr{load_u64(tag, mb2::kFbAddressOffset)};
    out.m_pitch = load_u32(tag, mb2::kFbPitchOffset);
    out.m_width = load_u32(tag, mb2::kFbWidthOffset);
    out.m_height = load_u32(tag, mb2::kFbHeightOffset);
    out.m_bpp = load_u8(tag, mb2::kFbBppOffset);
    out.m_type = static_cast<FramebufferType>(load_u8(tag, mb2::kFbTypeOffset));
    if (out.m_type == FramebufferType::kRgb) {
        if (tag.size() < mb2::kFbColorInfoOffset + mb2::kFbRgbInfoSize) {
            return ParseStatus::kTagTooShort;
        }
        constexpr size_t kAt = mb2::kFbColorInfoOffset;
        out.m_red = ColorField{load_u8(tag, kAt), load_u8(tag, kAt + 1)};
        out.m_green = ColorField{load_u8(tag, kAt + 2), load_u8(tag, kAt + 3)};
        out.m_blue = ColorField{load_u8(tag, kAt + 4), load_u8(tag, kAt + 5)};
    }
    return ParseStatus::kOk;
}

}  // namespace detail

// Parses the boot information in `info`, which holds at least its total_size
// bytes; `phys` is its physical address, recorded for the PMM. Tags of types
// the kernel does not use, or does not know, are skipped by their size. A
// later tag of a type that appears once replaces an earlier one; modules
// accumulate. On an error `out` holds what was parsed before it.
[[nodiscard]] constexpr ParseStatus parse(lib::Span<const char> info, mm::PhysAddr phys,
                                          BootInfo& out) {
    using detail::load_u32;
    out.reset();
    out.m_phys = phys;
    if (info.size() < mb2::kInfoHeaderSize + mb2::kEndTagSize) {
        return ParseStatus::kBadTotalSize;
    }
    const uint32_t total = load_u32(info, 0);
    if (total < mb2::kInfoHeaderSize + mb2::kEndTagSize || total > mb2::kMaxInfoSize ||
        total > info.size()) {
        return ParseStatus::kBadTotalSize;
    }
    out.m_size = total;

    // Invariant: pos <= total, and pos is a multiple of 8.
    size_t pos = mb2::kInfoHeaderSize;
    while (total - pos >= mb2::kTagHeaderSize) {
        const uint32_t type = load_u32(info, pos + mb2::kTypeOffset);
        const uint32_t size = load_u32(info, pos + mb2::kSizeOffset);
        if (size < mb2::kTagHeaderSize || size > total - pos) {
            return ParseStatus::kBadTagSize;
        }
        const lib::Span<const char> tag = info.subspan(pos, size);

        ParseStatus status = ParseStatus::kOk;
        switch (static_cast<mb2::TagType>(type)) {
        case mb2::TagType::kEnd:
            return ParseStatus::kOk;
        case mb2::TagType::kCommandLine:
            status = detail::read_string(tag, mb2::kStringOffset, out.m_command_line);
            break;
        case mb2::TagType::kBootloaderName:
            status = detail::read_string(tag, mb2::kStringOffset, out.m_bootloader_name);
            break;
        case mb2::TagType::kModule: {
            Module found;
            status = detail::read_module(tag, found);
            if (status == ParseStatus::kOk) {
                if (out.m_module_count < kMaxModules) {
                    out.m_modules[out.m_module_count++] = found;
                } else {
                    ++out.m_modules_dropped;
                }
            }
            break;
        }
        case mb2::TagType::kBasicMemoryInfo:
            if (size < mb2::kBasicMemoryInfoSize) {
                status = ParseStatus::kTagTooShort;
            } else {
                out.m_has_basic_memory = true;
                out.m_mem_lower_kib = load_u32(tag, mb2::kMemLowerOffset);
                out.m_mem_upper_kib = load_u32(tag, mb2::kMemUpperOffset);
            }
            break;
        case mb2::TagType::kMemoryMap:
            status = detail::read_memory_map(tag, out.m_memory_map);
            out.m_has_memory_map = status == ParseStatus::kOk;
            break;
        case mb2::TagType::kFramebuffer:
            status = detail::read_framebuffer(tag, out.m_framebuffer);
            out.m_has_framebuffer = status == ParseStatus::kOk;
            break;
        case mb2::TagType::kEfi64SystemTable:
            if (size < mb2::kEfi64SystemTableSize) {
                status = ParseStatus::kTagTooShort;
            } else {
                out.m_firmware = Firmware::kUefi;
                out.m_efi_system_table =
                    mm::PhysAddr{detail::load_u64(tag, mb2::kEfiPointerOffset)};
            }
            break;
        case mb2::TagType::kEfi32SystemTable:
            if (size < mb2::kEfi32SystemTableSize) {
                status = ParseStatus::kTagTooShort;
            } else {
                out.m_firmware = Firmware::kUefi;
                out.m_efi_system_table =
                    mm::PhysAddr{detail::load_u32(tag, mb2::kEfiPointerOffset)};
            }
            break;
        case mb2::TagType::kEfiMemoryMap:
            out.m_firmware = Firmware::kUefi;  // not read: the Multiboot2 memory map is enough
            ++out.m_unused_tag_count;
            break;
        case mb2::TagType::kAcpiOldRsdp:
            // The new RSDP wins whatever the tags' order.
            if (!out.m_acpi_rsdp_new) {
                out.m_acpi_rsdp = tag.subspan(mb2::kAcpiRsdpOffset, size - mb2::kAcpiRsdpOffset);
            }
            break;
        case mb2::TagType::kAcpiNewRsdp:
            out.m_acpi_rsdp = tag.subspan(mb2::kAcpiRsdpOffset, size - mb2::kAcpiRsdpOffset);
            out.m_acpi_rsdp_new = true;
            break;
        default:
            ++out.m_unused_tag_count;
            break;
        }
        if (status != ParseStatus::kOk) {
            return status;
        }
        ++out.m_tag_count;

        // The next tag starts at the next multiple of 8. pos + size <= total <=
        // kMaxInfoSize, so this cannot overflow.
        pos = (pos + size + mb2::kInfoAlignment - 1) & ~(mb2::kInfoAlignment - 1);
        if (pos > total) {
            break;
        }
    }
    return ParseStatus::kMissingEndTag;
}

// ---- The kernel's boot information -------------------------------------------------

// Maps the structure at `info_phys` (GRUB's EBX) with phys_to_virt() and parses
// it. Call once, before the console needs the framebuffer and before the PMM.
[[nodiscard]] ParseStatus init(mm::PhysAddr info_phys);

// True once init() has succeeded.
[[nodiscard]] bool ready();

// The parsed information. Empty until init() succeeds.
[[nodiscard]] const BootInfo& info();

// Logs the boot loader, the command line, the memory map, the framebuffer and
// the modules (kInfo), and the tag counts (kDebug).
void log_summary();

}  // namespace valk::boot
