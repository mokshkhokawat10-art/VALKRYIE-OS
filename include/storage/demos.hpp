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

// The storage I/O and partition demonstration (ROADMAP 9.3, ARCHITECTURE.md §7).
// With "iodemo" kmain starts the "io-demo" process, which works on the
// partitioned development disk (`make part-disk`; sector 0 must carry its
// signature, or only parts 1 and 10-12 run) through the storage I/O manager:
//   1. device enumeration: every device, its disk and its name;
//   2. MBR detection: the boot-time scan, its signature and four entries;
//   3. partition enumeration: ata0p1 and ata0p2, their parent, start and size;
//   4. partition-relative reads: the partitions' marked first and last
//      sectors equal the disk's sectors at their offsets;
//   5. multi-sector reads: 300 sectors in one call (three requests), equal
//      to the disk's, and an unaligned byte range over 290 sectors;
//   6. multi-sector writes: the previous run's 300-sector pattern in p2 must
//      still be there; this run's, read back through p2 and the disk; flush;
//   7. byte ranges: across sector boundaries with read-modify-write of the
//      partial sectors, every byte around them unchanged; on the whole disk;
//   8. refusals: past and across a partition's end, overflowing offsets,
//      zero, too large, wrong-size and null buffers; writes past p2 leave
//      the EBR and p2's last sector unchanged;
//   9. locking: a DeviceGuard on p2 blocks a read of p1 (same disk); a wait
//      that times out; a thread that ends holding the lock; two threads
//      doing read-modify-writes on one sector lose nothing;
//  10. a device that fails mid-transfer: the error, its sector, the work
//      done before it, and the lock released;
//  11. RAM disks: an MBR with extended and overlapping entries, partition
//      bounds, kBusy while partitions exist, tables that are not MBR, and
//      4096-byte sectors;
//  12. the ATA layer beneath, and the Phase 9.2 disk if attached (read only).
// The last line counts the checks. After start_ata(), the boot-time partition
// scan and sched::init().
void start_io_demo();

// The FAT32 demonstration (ROADMAP 9.4, ARCHITECTURE.md §8). With "fatdemo"
// kmain starts the "fat-demo" process, which works on the FAT32 development
// disk (`make fat-disk`; sector 0 must carry its signature, or only part 1
// runs), through the file services as the shell does, the VFS and the
// FAT32 driver's diagnostics:
//   1. detection: the file system on every block device; the disk's MBR and
//      its partition 3 are not taken for FAT32;
//   2. the boot sector and BPB, FSInfo against the FAT scan, FAT[0] and [1];
//   3. mounting: unmount the boot mount, mount elsewhere; refusals: the same
//      device twice, no file system, no device, an open file, the current
//      directory inside, rm of a mount point;
//   4. what mtools wrote: short names with lower-case flags, long names, the
//      short alias of a long name, any case, nested directories, a file of
//      31 clusters read in odd pieces, an empty file, a directory of 40
//      entries over several clusters, directory order;
//   5. persistence: the previous run's record and 1500-line pattern;
//   6. create, write (pieces that cross sectors and clusters), append,
//      overwrite in place, truncate, remove; numeric tails; invalid, taken
//      and too long names; open files and non-empty directories refused;
//      40 long-named files growing a directory; no cluster lost;
//   7. two threads writing two files at once;
//   8. errors on partition 2: a looping chain, a reserved value and a bad
//      cluster inside chains (kCorrupt, never freed); a full volume (all or
//      nothing, then exactly full); FSInfo on the disk; a read-only mount;
//   9. the MBR, the gap before partition 1, partition 3, the sectors after
//      it and the disk's last sector unchanged; both FAT copies identical;
//  10. this run's record and files for the next boot and for mtools, and
//      partition 1 mounted again where the boot put it.
// The last line counts the checks. After the boot-time mounts (fs/mounts.hpp)
// and sched::init().
void start_fat32_demo();

// The storage driver demonstration (ROADMAP 11, ARCHITECTURE.md §7). With
// "diskdemo" kmain starts the "disk-demo" process, which works on every
// VirtIO block and SATA disk the drivers registered:
//   1. the disks: geometry, DMA and interrupt capability, the record in the
//      device registry under the PCI function bound to virtio-blk or ahci,
//      the request queue; what sector 0 says (scratch, error or other disk);
//   2. on a scratch disk (sector 0 begins "VALKRYIE-SCRATCH v1"; only these
//      are written): the previous run's record and 1 MiB pattern; 1 MiB written
//      and read back through the I/O manager with several requests in flight;
//      completions by interrupt; four threads reading at once past the I/O
//      manager's lock; a byte range across sectors; the last sector; a flush;
//      refused requests that never reach the driver; this run's record;
//   3. FAT32 volumes mounted from VirtIO or SATA disks: the previous run's
//      file, a file over many clusters written and read back, a copy from one
//      such volume to another, a sync;
//   4. an error disk (sector 0 "VALKRYIE-ERROR v1", QEMU failing sector 1000):
//      the failure reported as a device error, the device still in service.
// The last line counts the checks. After the boot-time mounts and sched::init().
void start_disk_demo();

}  // namespace valk::storage
