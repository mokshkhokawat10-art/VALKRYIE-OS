#pragma once

// The VirtIO block driver (ROADMAP 11.5, ARCHITECTURE.md §7): a virtio-blk PCI
// function (1AF4:1001 transitional, 1AF4:1042 modern) as a block device of the
// storage registry, vblk0, vblk1, ... It drives the modern interface only.
//
//   attach()   the transport (virtio/pci_transport.hpp: capabilities, BARs
//              above 4 GiB through the uncached mapping), reset, feature
//              negotiation (VERSION_1 required; RO, BLK_SIZE, FLUSH, SIZE_MAX,
//              SEG_MAX used when offered), the device configuration, virtqueue
//              0 (virtio/virtqueue.hpp: up to 128 entries), MSI-X entry 0 for
//              the queue (else INTx, else polling), DRIVER_OK; then GET_ID for
//              the serial and the disk registered (add_disk())
//   I/O        through the shared request engine (drivers/request_queue.hpp):
//              8 slots of 16 KiB bounce buffers below 4 GiB, each a chain of
//              three descriptors (header, data, status); a long request keeps
//              several in flight; completions by interrupt; a slot not back
//              within 8 s (flush 30 s) resets the device and sets it up again
//   start()    one read of sector 0 after the scheduler runs, to see whether
//              the completion came by interrupt
//   detach()   refused while the disk or a partition is in use; else the disk
//              is unregistered, the device reset, the interrupt and the
//              memory given back. attach() later registers it as before
//
// Not supported, and said so in the device's status line: legacy-only devices,
// virtio structures in I/O space, a device without VERSION_1, block sizes
// outside 512-4096, multiple queues (only queue 0 is used), discard and write
// zeroes, configuration changes at run time (a resize is not noticed).

#include "drivers/driver.hpp"

namespace valk::drivers::virtio_blk {

[[nodiscard]] Driver& driver();

}  // namespace valk::drivers::virtio_blk
