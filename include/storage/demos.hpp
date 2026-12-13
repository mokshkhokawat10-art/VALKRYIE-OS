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

// The ATA disk demonstration (ROADMAP 9.2, ARCHITECTURE.md §7). With "atademo"
// kmain starts the "ata-demo" process, which works on the first ATA disk the
// probe registered (storage/ata_disks.hpp):
//   1. detection: what each of the four drive positions holds;
//   2. identification: IDENTIFY DEVICE's model, serial, firmware, capacity and
//      sector size, as the block device reports them;
//   3. sector 0, which must carry the development disk's header (`make disk`);
//      without it the demonstration writes nothing;
//   4. persistence: sector 1 records the previous run, whose pattern in
//      sectors 2-9 must still be there; then this run's pattern and record,
//      read back, and FLUSH CACHE;
//   5. a full 128-sector write and read, and the same read in four parts;
//   6. the last valid sector (the header's footer), and sectors 0 and the
//      last overwritten, read back and restored;
//   7. invalid requests refused before the drive sees them;
//   8. errors from the drive itself: a read past the end sent to the channel
//      directly (ERR, the error register), the next command, IDENTIFY on an
//      empty position;
//   9. two threads writing and reading on the same channel at once;
//  10. a RAM disk beside the ATA disk, through the same interface.
// The last line counts the checks. After start_ata() and sched::init().
void start_ata_demo();

}  // namespace valk::storage
