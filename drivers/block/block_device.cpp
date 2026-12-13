// The block device interface's common part (ROADMAP 9.1, drivers/block_device.hpp):
// the checks every request passes before a backend sees it, and the counters.

#include "drivers/block_device.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "lib/span.hpp"
#include "memory/layout.hpp"

namespace valk::drivers::block {

Status BlockDevice::init() {
    if (m_initialized) {
        return Status::kOk;
    }
    Info info;
    if (const Status status = do_init(info); status != Status::kOk) {
        return status;
    }
    // A backend that reports a geometry the checks cannot work with is not
    // brought up: every later request would be computed from it.
    if (!is_valid(info.m_geometry)) {
        return Status::kBadGeometry;
    }
    m_info = info;
    m_stats = Stats{};
    m_initialized = true;
    return Status::kOk;
}

bool BlockDevice::available() const {
    return m_initialized && do_present();
}

Status BlockDevice::check(uint64_t lba, uint32_t count, const void* buffer, size_t size,
                          bool write) const {
    if (!m_initialized) {
        return Status::kNotInitialized;
    }
    if (!do_present()) {
        return Status::kOffline;
    }
    if (write && read_only()) {
        return Status::kReadOnly;
    }
    if (const Status status = check_request(m_info.m_geometry, lba, count, size);
        status != Status::kOk) {
        return status;
    }
    // The buffer: kernel memory, so that no request reaches a user page or a
    // non-canonical address (ring-3 data gets here only as a kernel copy made
    // through memory/user_access.hpp), and no wrap past the top of the
    // address space. A pointer-to-integer cast, allowed outside the memory
    // module (CLAUDE.md rule 6).
    if (buffer == nullptr) {
        return Status::kBadBuffer;
    }
    const uintptr_t start = reinterpret_cast<uintptr_t>(buffer);
    if (!mm::is_kernel_range(start, size) || !do_accepts_buffer(start, size)) {
        return Status::kBadBuffer;
    }
    return Status::kOk;
}

Status BlockDevice::read(uint64_t lba, uint32_t count, lib::Span<uint8_t> buffer) {
    if (const Status status = check(lba, count, buffer.data(), buffer.size(), false);
        status != Status::kOk) {
        arch::InterruptGuard guard;
        ++m_stats.m_refused;
        return status;
    }
    const Status status = do_read(lba, count, buffer);
    arch::InterruptGuard guard;
    if (status == Status::kOk) {
        ++m_stats.m_reads;
        m_stats.m_sectors_read += count;
    } else {
        ++m_stats.m_errors;
    }
    return status;
}

Status BlockDevice::write(uint64_t lba, uint32_t count, lib::Span<const uint8_t> data) {
    if (const Status status = check(lba, count, data.data(), data.size(), true);
        status != Status::kOk) {
        arch::InterruptGuard guard;
        ++m_stats.m_refused;
        return status;
    }
    const Status status = do_write(lba, count, data);
    arch::InterruptGuard guard;
    if (status == Status::kOk) {
        ++m_stats.m_writes;
        m_stats.m_sectors_written += count;
    } else {
        ++m_stats.m_errors;
    }
    return status;
}

Stats BlockDevice::stats() const {
    arch::InterruptGuard guard;
    return m_stats;
}

Status BlockDevice::flush() {
    if (!m_initialized) {
        return Status::kNotInitialized;
    }
    if (!do_present()) {
        return Status::kOffline;
    }
    if (!has(kCapabilityFlush)) {
        return Status::kOk;
    }
    return do_flush();
}

}  // namespace valk::drivers::block
