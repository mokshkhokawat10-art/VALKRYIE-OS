#pragma once

// The Multiboot2 boot information format (Multiboot2 specification 2.0, §3.6):
// the constants the parser (boot/boot_info.hpp) needs. GRUB passes the
// structure's physical address in EBX; it is 8-byte aligned and starts with
// u32 total_size, u32 reserved. Tags follow, each 8-byte aligned, each starting
// with u32 type, u32 size (the size does not include the padding to the next
// tag), up to an end tag of type 0 and size 8. All fields are little-endian.
// Offsets below are in bytes from the start of a tag.
//
// The kernel's own Multiboot2 header is boot/multiboot2_header.asm.

#include <stddef.h>
#include <stdint.h>

namespace valk::boot::mb2 {

// In EAX at the kernel entry (EDI at kmain since ROADMAP X.1).
inline constexpr uint32_t kBootloaderMagic = 0x36D76289;

inline constexpr size_t kInfoAlignment = 8;  // the structure and every tag
inline constexpr size_t kInfoHeaderSize = 8;
inline constexpr size_t kTagHeaderSize = 8;
inline constexpr size_t kEndTagSize = 8;

// A sanity bound on total_size. GRUB's structure is a few KiB; a value far
// above that means the address or the structure is wrong.
inline constexpr size_t kMaxInfoSize = 1024 * 1024;

enum class TagType : uint32_t {
    kEnd = 0,
    kCommandLine = 1,
    kBootloaderName = 2,
    kModule = 3,
    kBasicMemoryInfo = 4,
    kBiosBootDevice = 5,
    kMemoryMap = 6,
    kVbeInfo = 7,
    kFramebuffer = 8,
    kElfSections = 9,
    kApmTable = 10,
    kEfi32SystemTable = 11,
    kEfi64SystemTable = 12,
    kSmbios = 13,
    kAcpiOldRsdp = 14,
    kAcpiNewRsdp = 15,
    kNetworking = 16,
    kEfiMemoryMap = 17,
    kEfiBootServicesNotTerminated = 18,
    kEfi32ImageHandle = 19,
    kEfi64ImageHandle = 20,
    kImageLoadBase = 21,
};

// Header fields.
inline constexpr size_t kTypeOffset = 0;
inline constexpr size_t kSizeOffset = 4;

// Command line and boot loader name: a NUL-terminated string.
inline constexpr size_t kStringOffset = 8;

// Module: u32 mod_start, u32 mod_end (physical, end exclusive), then its
// command line as a NUL-terminated string.
inline constexpr size_t kModuleStartOffset = 8;
inline constexpr size_t kModuleEndOffset = 12;
inline constexpr size_t kModuleStringOffset = 16;

// Basic memory information: u32 mem_lower, u32 mem_upper, in KiB.
// EFI 32- and 64-bit system table tags: the table's physical address.
inline constexpr size_t kEfiPointerOffset = 8;
inline constexpr size_t kEfi32SystemTableSize = 12;
inline constexpr size_t kEfi64SystemTableSize = 16;

// ACPI old and new RSDP tags (ROADMAP 10.5): a copy of the RSDP after the
// header, 20 bytes (ACPI 1.0) or the RSDP's length (2.0 and later).
inline constexpr size_t kAcpiRsdpOffset = 8;

inline constexpr size_t kMemLowerOffset = 8;
inline constexpr size_t kMemUpperOffset = 12;
inline constexpr size_t kBasicMemoryInfoSize = 16;

// Memory map: u32 entry_size, u32 entry_version (0), then entries of
// entry_size bytes, a multiple of 8. An entry: u64 base_addr, u64 length,
// u32 type, u32 reserved. Larger entries from a later version keep these fields.
inline constexpr size_t kMmapEntrySizeOffset = 8;
inline constexpr size_t kMmapEntriesOffset = 16;
inline constexpr size_t kMmapEntryBaseOffset = 0;
inline constexpr size_t kMmapEntryLengthOffset = 8;
inline constexpr size_t kMmapEntryTypeOffset = 16;
inline constexpr size_t kMmapMinEntrySize = 24;

// Framebuffer: u64 address, u32 pitch, u32 width, u32 height, u8 bpp, u8 type,
// u16 reserved, then colour information that depends on the type. For RGB:
// u8 position and u8 mask size of red, green and blue.
inline constexpr size_t kFbAddressOffset = 8;
inline constexpr size_t kFbPitchOffset = 16;
inline constexpr size_t kFbWidthOffset = 20;
inline constexpr size_t kFbHeightOffset = 24;
inline constexpr size_t kFbBppOffset = 28;
inline constexpr size_t kFbTypeOffset = 29;
inline constexpr size_t kFbColorInfoOffset = 32;
inline constexpr size_t kFbCommonSize = 32;
inline constexpr size_t kFbRgbInfoSize = 6;

}  // namespace valk::boot::mb2
