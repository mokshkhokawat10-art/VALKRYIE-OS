#pragma once

// The RAM disk (ROADMAP 9.1, ARCHITECTURE.md §7): a block device whose sectors
// are kernel memory the caller provides, the first backend of the block
// device interface (drivers/block_device.hpp). Like every driver it gets its
// memory already mapped: core code allocates it (storage/ram_disks.hpp makes
// zero-filled, writable disks in the kernel heap) or points it at an existing
// image, such as a disk image GRUB could load as a module (read-only).
//
// Transfers are memory copies within the bounds the interface checked. The
// disk allocates nothing, ever: its storage is fixed when it is constructed.
// A buffer that overlaps the disk's own storage is refused (kBadBuffer), so a
// request can never copy a disk onto itself.

#include <stddef.h>
#include <stdint.h>

#include "drivers/block_device.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::drivers::block {

class RamDisk final : public BlockDevice {
public:
    static constexpr lib::StringView kModel = "VALKRYIE RAM disk";

    // A disk over `storage`, which must be kernel memory of a whole number
    // (at least one) of `sector_size` sectors and outlive the disk; init()
    // checks both (kBadGeometry, kBadBuffer). `read_only`: refuse writes.
    constexpr RamDisk(lib::Span<uint8_t> storage, uint32_t sector_size, bool read_only)
        : m_storage(storage), m_sector_size(sector_size), m_read_only(read_only) {}

    // The memory behind the disk, for its owner (to free it).
    [[nodiscard]] lib::Span<uint8_t> storage() const { return m_storage; }

private:
    [[nodiscard]] Status do_init(Info& info) override;
    [[nodiscard]] Status do_read(uint64_t lba, uint32_t count,
                                 lib::Span<uint8_t> buffer) override;
    [[nodiscard]] Status do_write(uint64_t lba, uint32_t count,
                                  lib::Span<const uint8_t> data) override;
    [[nodiscard]] bool do_accepts_buffer(uintptr_t start, size_t size) const override;

    // The bytes of `count` sectors from `lba`: a subspan of the storage.
    [[nodiscard]] lib::Span<uint8_t> sectors(uint64_t lba, uint32_t count) const;

    lib::Span<uint8_t> m_storage;
    uint32_t m_sector_size = 0;
    bool m_read_only = false;
};

}  // namespace valk::drivers::block
