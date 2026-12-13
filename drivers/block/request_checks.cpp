// Compile-time checks of the block layer's request validation (ROADMAP 9.1):
// drivers/block_device.hpp's check_request() and geometry rules, and the
// kernel-range test behind the buffer check (memory/layout.hpp). `make`
// compiles this file, so a broken rule stops the build. Nothing here is
// linked into a function.

#include <stdint.h>

#include "drivers/block_device.hpp"
#include "memory/layout.hpp"

namespace valk::drivers::block {

namespace {

// A 1 MiB disk of 512-byte sectors, and a 8 KiB one of 4096-byte sectors.
constexpr Geometry kSmall{.m_sector_size = 512, .m_sector_count = 2048};
constexpr Geometry kLarge{.m_sector_size = 4096, .m_sector_count = 2};

// Sector sizes: powers of two from 512 to 4096 only.
static_assert(is_valid_sector_size(512) && is_valid_sector_size(1024) &&
              is_valid_sector_size(4096));
static_assert(!is_valid_sector_size(0) && !is_valid_sector_size(256) &&
              !is_valid_sector_size(768) && !is_valid_sector_size(8192));
static_assert(sector_shift(512) == 9 && sector_shift(4096) == 12);
static_assert(is_valid(kSmall) && is_valid(kLarge));
static_assert(!is_valid(Geometry{.m_sector_size = 512, .m_sector_count = 0}));
static_assert(!is_valid(Geometry{.m_sector_size = 512, .m_sector_count = kMaxSectorCount + 1}));

// Requests inside the device, with buffers of the exact size.
static_assert(check_request(kSmall, 0, 1, 512) == Status::kOk);
static_assert(check_request(kSmall, 2047, 1, 512) == Status::kOk);
static_assert(check_request(kSmall, 2040, 8, 4096) == Status::kOk);
static_assert(check_request(kSmall, 0, kMaxRequestSectors, kMaxRequestSectors * 512) ==
              Status::kOk);
static_assert(check_request(kLarge, 1, 1, 4096) == Status::kOk);

// Counts.
static_assert(check_request(kSmall, 0, 0, 0) == Status::kZeroCount);
static_assert(check_request(kSmall, 0, kMaxRequestSectors + 1, (kMaxRequestSectors + 1) * 512) ==
              Status::kTooManySectors);

// Ranges: the end of the device, and no overflow of lba + count.
static_assert(check_request(kSmall, 2048, 1, 512) == Status::kOutOfRange);
static_assert(check_request(kSmall, 2047, 2, 1024) == Status::kOutOfRange);
static_assert(check_request(kSmall, UINT64_MAX, 2, 1024) == Status::kOutOfRange);
static_assert(check_request(kSmall, UINT64_MAX - 1, 2, 1024) == Status::kOutOfRange);
static_assert(check_request(kLarge, 2, 1, 4096) == Status::kOutOfRange);

// Buffer sizes: exactly count * sector size.
static_assert(check_request(kSmall, 0, 1, 511) == Status::kBadBufferSize);
static_assert(check_request(kSmall, 0, 1, 513) == Status::kBadBufferSize);
static_assert(check_request(kSmall, 0, 8, 2048) == Status::kBadBufferSize);
static_assert(check_request(kLarge, 0, 1, 512) == Status::kBadBufferSize);

// Buffers: the kernel half only, without wrapping past the top.
static_assert(mm::is_kernel_range(mm::kKernelHalfBase, 512));
static_assert(mm::is_kernel_range(mm::kHeapBase, uint64_t{1} << 20));
static_assert(mm::is_kernel_range(0xFFFF'FFFF'FFFF'FE00, 512));  // ends at 2^64
static_assert(!mm::is_kernel_range(0xFFFF'FFFF'FFFF'FF00, 512));  // wraps
static_assert(!mm::is_kernel_range(0, 512));
static_assert(!mm::is_kernel_range(mm::kUserBase, 512));
static_assert(!mm::is_kernel_range(mm::kKernelHalfBase - 512, 512));

}  // namespace

}  // namespace valk::drivers::block
