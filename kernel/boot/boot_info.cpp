#include "boot/boot_info.hpp"

#include "core/log.hpp"
#include "memory/phys_map.hpp"

namespace valk::boot {

namespace {

// A global, not a stack object: a BootInfo is larger than CLAUDE.md allows on
// the stack, and the views in it must outlive init().
constinit BootInfo boot_info;
constinit bool parsed = false;

lib::StringView framebuffer_type_name(FramebufferType type) {
    switch (type) {
    case FramebufferType::kIndexed:
        return "indexed";
    case FramebufferType::kRgb:
        return "RGB";
    case FramebufferType::kEgaText:
        return "EGA text";
    }
    return "unknown type";
}

}  // namespace

ParseStatus init(mm::PhysAddr info_phys) {
    parsed = false;
    // A power-of-two mask, not %: no 64-bit division on i686 (CLAUDE.md).
    if ((info_phys.value() & (mb2::kInfoAlignment - 1)) != 0) {
        return ParseStatus::kMisaligned;
    }

    // The fixed header first, for total_size; then the whole structure.
    mm::VirtAddr header;
    if (!mm::phys_to_virt(info_phys, mb2::kInfoHeaderSize, header)) {
        return ParseStatus::kNotMapped;
    }
    const uint32_t total = detail::load_u32(
        lib::Span<const char>{header.as_ptr<const char>(), mb2::kInfoHeaderSize}, 0);
    if (total < mb2::kInfoHeaderSize + mb2::kEndTagSize || total > mb2::kMaxInfoSize) {
        return ParseStatus::kBadTotalSize;
    }
    mm::VirtAddr base;
    if (!mm::phys_to_virt(info_phys, total, base)) {
        return ParseStatus::kNotMapped;
    }

    const ParseStatus status =
        parse(lib::Span<const char>{base.as_ptr<const char>(), total}, info_phys, boot_info);
    parsed = status == ParseStatus::kOk;
    return status;
}

bool ready() {
    return parsed;
}

const BootInfo& info() {
    return boot_info;
}

void log_summary() {
    log::info("boot: loader \"%s\", command line \"%s\"", boot_info.bootloader_name(),
              boot_info.command_line());
    // Only for UEFI, so that a BIOS boot logs what it did before (ROADMAP 7.6).
    if (boot_info.firmware() == Firmware::kUefi) {
        log::info("boot: UEFI firmware, EFI system table at 0x%016X",
                  boot_info.efi_system_table().value());
    }

    if (boot_info.has_memory_map()) {
        const MemoryMap& map = boot_info.memory_map();
        log::info("boot: memory map, %u regions, %u MiB available", map.size(),
                  map.available_bytes() >> 20);
        for (const MemoryRegion region : map) {
            // Inclusive bounds, as firmware tables print them.
            const uint64_t first = region.m_base.value();
            const uint64_t last = region.m_length == 0 ? first : first + region.m_length - 1;
            const lib::StringView name = memory_type_name(region.m_type);
            if (name.empty()) {
                log::info("boot:   [0x%016X-0x%016X] type %u", first, last,
                          static_cast<uint32_t>(region.m_type));
            } else {
                log::info("boot:   [0x%016X-0x%016X] %s", first, last, name);
            }
        }
    } else {
        log::warn("boot: the loader passed no memory map");
    }

    if (boot_info.has_framebuffer()) {
        const FramebufferInfo& fb = boot_info.framebuffer();
        log::info("boot: framebuffer %ux%u, %u bpp, %s, pitch %u, at 0x%08X", fb.m_width,
                  fb.m_height, fb.m_bpp, framebuffer_type_name(fb.m_type), fb.m_pitch,
                  fb.m_address.value());
    }

    for (const Module& mod : boot_info.modules()) {
        log::info("boot: module at 0x%08X, %u bytes, \"%s\"", mod.m_start.value(),
                  mod.m_end.value() - mod.m_start.value(), mod.m_command_line);
    }
    if (boot_info.modules_dropped() > 0) {
        log::warn("boot: %u more modules ignored (at most %u)", boot_info.modules_dropped(),
                  kMaxModules);
    }

    log::debug("boot: %u tags, %u not used, information at 0x%08X, %u bytes",
               boot_info.tag_count(), boot_info.unused_tag_count(),
               boot_info.phys_address().value(), boot_info.size());
}

}  // namespace valk::boot
