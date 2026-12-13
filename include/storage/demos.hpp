#pragma once

// The block device demonstration (ROADMAP 9.1, ARCHITECTURE.md §7). With
// "blkdemo" on the kernel command line, kmain starts the "blk-demo" process,
// a kernel thread that exercises the block device subsystem through its
// public interfaces only:
//   1. the registry: a 1 MiB RAM disk from the factory (ram0); a read-only
//      RAM disk over a prepared image with 4096-byte sectors (ram1); devices
//      whose init() fails (bad sector sizes, too little or no storage), which
//      are not registered; a duplicate registration; enumeration in id order;
//      lookup by id and by name;
//   2. I/O on ram0: a fresh disk reads zeros; multi-sector and last-sector
//      writes read back;
//   3. refusals: past the end, crossing the end, LBA overflow, zero and too
//      many sectors, wrong buffer sizes, null, user-half and wrapping
//      buffers, a buffer inside the disk's own storage, a write to the
//      read-only disk; each one leaves the buffer, the guard bytes around it
//      and the disks' contents untouched;
//   4. the file-system boundary (fs/volume.hpp): byte writes and reads across
//      a sector boundary, unaligned multi-sector reads, range checks, a
//      read-only volume, and unregistration refused while a volume is open;
//   5. stable ids: an id and a name are not reused after their device went;
//   6. that every frame and heap block came back.
// Everything is in the kernel log; the last line counts the checks.

namespace valk::storage {

// Starts the "blk-demo" process. After storage::init(), the heap and sched::init().
void start_demos();

}  // namespace valk::storage
