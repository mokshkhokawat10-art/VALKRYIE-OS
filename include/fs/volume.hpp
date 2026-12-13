#pragma once

// A volume: what a disk-backed file system sees of its storage (ROADMAP 9.1,
// ARCHITECTURE.md §8). The boundary between the VFS side and the block device
// subsystem: a file system to come (FAT, say) reads and writes its volume,
// never a driver, and hands the VFS fs::Node objects (fs/node.hpp), never
// sectors. The VFS and ramfs do not change and do not use volumes.
//
// A volume holds one registered block device open (storage::open()), so the
// device cannot be unregistered under it, and offers:
//   - whole sectors, through the device's checked read()/write()/flush();
//   - bytes at any offset (a superblock, a FAT entry that crosses a sector),
//     through a caller-provided scratch sector: partial sectors are read into
//     it, and written by read-modify-write. Nothing is allocated.
// Every request is still checked by the device (drivers/block_device.hpp); a
// volume adds the byte range check against its size.
//
// Not synchronized: one thread at a time per volume and per device.

#include <stddef.h>
#include <stdint.h>

#include "drivers/block_device.hpp"
#include "lib/span.hpp"
#include "storage/registry.hpp"

namespace valk::fs {

class Volume {
public:
    Volume() = default;
    // Closes the device if it is still open. A volume is a local object of
    // its file system's code, never a global (no global destructors).
    ~Volume() { close(); }

    Volume(const Volume&) = delete;
    Volume& operator=(const Volume&) = delete;

    // Opens the registered device `id`: kOk or kNotFound. The volume must be closed.
    [[nodiscard]] storage::Status open(storage::DeviceId id);
    // Closes the device; nothing happens if none is open.
    void close();

    [[nodiscard]] bool is_open() const { return m_device != nullptr; }
    [[nodiscard]] storage::DeviceId device_id() const { return m_id; }

    // The device's geometry. The volume must be open.
    [[nodiscard]] uint32_t sector_size() const;
    [[nodiscard]] uint64_t sector_count() const;
    [[nodiscard]] uint64_t size_bytes() const;
    [[nodiscard]] bool read_only() const;

    // Whole sectors, as BlockDevice::read()/write()/flush().
    [[nodiscard]] drivers::block::Status read_sectors(uint64_t lba, uint32_t count,
                                                      lib::Span<uint8_t> buffer);
    [[nodiscard]] drivers::block::Status write_sectors(uint64_t lba, uint32_t count,
                                                       lib::Span<const uint8_t> data);
    [[nodiscard]] drivers::block::Status flush();

    // `out.size()` bytes from byte `offset`. `scratch` must be exactly one
    // sector (kBadBufferSize) and must not overlap `out`. kOutOfRange unless
    // the whole range lies in the volume; nothing is read then.
    [[nodiscard]] drivers::block::Status read_bytes(uint64_t offset, lib::Span<uint8_t> out,
                                                    lib::Span<uint8_t> scratch);
    // `data` at byte `offset`; the rest of a partly covered sector is kept.
    // kReadOnly on a read-only device, before anything is read or written.
    [[nodiscard]] drivers::block::Status write_bytes(uint64_t offset,
                                                     lib::Span<const uint8_t> data,
                                                     lib::Span<uint8_t> scratch);

private:
    // kOk if [offset, offset + size) lies in the volume and `scratch` is one sector.
    [[nodiscard]] drivers::block::Status check_bytes(uint64_t offset, size_t size,
                                                     lib::Span<uint8_t> scratch) const;

    drivers::block::BlockDevice* m_device = nullptr;
    storage::DeviceId m_id = storage::kNoDevice;
};

}  // namespace valk::fs
