// The VirtIO block driver (ROADMAP 11.5, include/drivers/virtio_blk.hpp).

#include "drivers/virtio_blk.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "drivers/block_device.hpp"
#include "drivers/driver.hpp"
#include "drivers/request_queue.hpp"
#include "drivers/virtio/pci_transport.hpp"
#include "drivers/virtio/virtio.hpp"
#include "drivers/virtio/virtqueue.hpp"
#include "lib/fixed_string.hpp"
#include "lib/new.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::drivers::virtio_blk {

namespace {

namespace vio = drivers::virtio;
using block::Op;
using block::QueueStats;
using block::RequestQueue;
using block::SlotRequest;

constexpr PciMatch kMatches[] = {
    {vio::kVendor, vio::kDeviceBlockTransitional},
    {vio::kVendor, vio::kDeviceBlockModern},
};

constexpr size_t kMaxInstances = 8;
constexpr uint16_t kMaxQueueEntries = 128;  // one page of rings (queue_layout(128): 3344 bytes)
constexpr size_t kSlots = RequestQueue::kMaxSlots;
constexpr uint32_t kChunkBytes = 16 * 1024;
constexpr uint32_t kRequestTimeoutMs = 8000;
constexpr uint32_t kFlushTimeoutMs = 30'000;
constexpr uint32_t kResetTimeoutMs = 1000;
constexpr uint32_t kGetIdTimeoutMs = 2000;
constexpr uint8_t kCommandGetId = 1;
constexpr uint16_t kDescriptorsPerSlot = 3;
// Each slot's header and status byte in the header page.
constexpr size_t kHeaderStride = 32;
constexpr size_t kStatusOffset = vio::kBlkHeaderBytes;
constexpr uint8_t kStatusUnset = 0xFF;  // no device writes it: a missing status is seen
constexpr size_t kMaxStatus = 63;

static_assert(vio::queue_layout(kMaxQueueEntries).m_bytes <= 4096, "the rings fit one page");
static_assert(kSlots * kDescriptorsPerSlot <= kMaxQueueEntries / 2, "slots fit a small queue");
static_assert(kSlots * kHeaderStride <= 4096, "the headers fit one page");

struct RequestHeader {
    uint32_t m_type;
    uint32_t m_reserved;
    uint64_t m_sector;
};
static_assert(sizeof(RequestHeader) == vio::kBlkHeaderBytes, "virtio_blk_req header");

// start()'s sector (not on the stack: up to 4 KiB).
constinit uint8_t probe_sector[block::kMaxSectorSize] = {};

class Instance;

// The disk the registry sees.
class Disk final : public block::BlockDevice {
public:
    constexpr Disk() = default;
    void bind(Instance& instance) { m_instance = &instance; }

private:
    [[nodiscard]] block::Status do_init(block::Info& info) override;
    [[nodiscard]] block::Status do_read(uint64_t lba, uint32_t count,
                                        lib::Span<uint8_t> buffer) override;
    [[nodiscard]] block::Status do_write(uint64_t lba, uint32_t count,
                                         lib::Span<const uint8_t> data) override;
    [[nodiscard]] block::Status do_flush() override;
    [[nodiscard]] bool do_present() const override;
    [[nodiscard]] bool do_queue_stats(QueueStats& out) const override;

    Instance* m_instance = nullptr;
};

void on_interrupt(void* context);

class Instance final : public block::QueueBackend {
public:
    constexpr Instance() = default;

    [[nodiscard]] bool bound() const { return m_device != nullptr; }
    [[nodiscard]] const PciDevice* last_device() const { return m_last_device; }
    [[nodiscard]] PciDevice* device() const { return m_device; }

    // Before attach(): every field fresh, the disk object too (its registry
    // state starts over: BlockDevice::init() runs again).
    void begin(PciDevice& device) {
        m_device = &device;
        m_last_device = &device;
        m_transport = vio::PciTransport{};
        m_queue = vio::SplitQueue{};
        m_requests.clear();
        m_rings = DmaBuffer{};
        m_headers = DmaBuffer{};
        m_pool = DmaBuffer{};
        m_offered = 0;
        m_accepted = 0;
        m_sectors = 0;
        m_sector_size = 512;
        m_chunk = kChunkBytes;
        m_queue_size = 0;
        m_slots = 0;
        m_interrupt = InterruptKind::kNone;
        m_live = false;
        m_read_only = false;
        m_flush = false;
        m_config_changes = 0;
        m_bad_ids = 0;
        m_resets = 0;
        m_serial[0] = '\0';
        m_model[0] = '\0';
        m_name = {};
        for (SlotInfo& info : m_slot_info) {
            info = SlotInfo{};
        }
        new (&m_disk) Disk{};
        m_disk.bind(*this);
    }

    [[nodiscard]] Status attach();
    [[nodiscard]] Status start();
    [[nodiscard]] Status detach();
    // After a failed attach(): stop the device before its memory goes back.
    void abandon();
    // Not bound any more; the device it served is remembered.
    void unbind() {
        m_requests.clear();
        m_rings = DmaBuffer{};
        m_headers = DmaBuffer{};
        m_pool = DmaBuffer{};
        m_device = nullptr;
    }

    // The interrupt handler's part.
    void interrupt() {
        if (m_interrupt == InterruptKind::kIntx) {
            const uint8_t isr = m_transport.read_isr();  // lowers INTx
            if (isr == 0) {
                return;
            }
            if ((isr & vio::kIsrConfig) != 0) {
                ++m_config_changes;  // a resize: not supported, counted
            }
        }
        m_requests.interrupt();
    }

    // QueueBackend.
    [[nodiscard]] bool issue(size_t slot, const SlotRequest& request) override;
    void reap() override;
    [[nodiscard]] bool recover(block::Status reason) override;

    // For the Disk.
    [[nodiscard]] block::Status read(uint64_t lba, uint32_t count, lib::Span<uint8_t> buffer) {
        return m_requests.read(lba, count, buffer);
    }
    [[nodiscard]] block::Status write(uint64_t lba, uint32_t count,
                                      lib::Span<const uint8_t> data) {
        return m_requests.write(lba, count, data);
    }
    [[nodiscard]] block::Status flush() { return m_requests.flush(kFlushTimeoutMs); }
    [[nodiscard]] QueueStats queue_stats() const { return m_requests.stats(); }
    // Present while the queue serves requests: also while a reset recovers it
    // (requests then wait for it), not once it went offline.
    [[nodiscard]] bool present() const { return m_requests.ready() && !m_requests.offline(); }
    void fill_info(block::Info& info) const {
        info.m_kind = block::Kind::kVirtio;
        info.m_model = lib::StringView{m_model};
        info.m_geometry = block::Geometry{m_sector_size, m_sectors};
        info.m_capabilities = block::kCapabilityRead | block::kCapabilityDma |
                              (m_read_only ? 0 : block::kCapabilityWrite) |
                              (m_flush ? block::kCapabilityFlush : 0) |
                              (m_interrupt != InterruptKind::kNone ? block::kCapabilityInterrupts
                                                                   : 0);
    }

private:
    struct SlotInfo {
        Op m_op = Op::kRead;
        uint32_t m_bytes = 0;
    };

    [[nodiscard]] Status fail(Status status, lib::StringView why) {
        m_device->set_status(why);
        return status;
    }
    // Virtqueue 0 and DRIVER_OK, after the features: at attach and after a reset.
    [[nodiscard]] vio::TransportStatus start_queue();
    void log_features();
    void describe(lib::FixedString<kMaxStatus>& text, lib::StringView tail) const;

    PciDevice* m_device = nullptr;
    PciDevice* m_last_device = nullptr;
    vio::PciTransport m_transport;
    vio::SplitQueue m_queue;
    RequestQueue m_requests;
    DmaBuffer m_rings;
    DmaBuffer m_headers;
    DmaBuffer m_pool;
    vio::Features m_offered = 0;
    vio::Features m_accepted = 0;
    uint64_t m_sectors = 0;
    uint32_t m_sector_size = 512;
    uint32_t m_chunk = kChunkBytes;
    uint16_t m_queue_size = 0;
    size_t m_slots = 0;
    InterruptKind m_interrupt = InterruptKind::kNone;
    bool m_live = false;  // DRIVER_OK and the queue usable
    bool m_read_only = false;
    bool m_flush = false;
    uint64_t m_config_changes = 0;
    uint64_t m_bad_ids = 0;  // used-ring entries naming no slot's chain
    uint64_t m_resets = 0;
    char m_serial[vio::kBlkIdBytes + 1] = {};
    char m_model[48] = {};
    lib::StringView m_name;
    SlotInfo m_slot_info[kSlots] = {};
    Disk m_disk;
};

void on_interrupt(void* context) {
    static_cast<Instance*>(context)->interrupt();
}

// ---- The disk --------------------------------------------------------------------------

block::Status Disk::do_init(block::Info& info) {
    if (m_instance == nullptr || !m_instance->present()) {
        return block::Status::kNotPresent;
    }
    m_instance->fill_info(info);
    return block::Status::kOk;
}

block::Status Disk::do_read(uint64_t lba, uint32_t count, lib::Span<uint8_t> buffer) {
    return m_instance->read(lba, count, buffer);
}

block::Status Disk::do_write(uint64_t lba, uint32_t count, lib::Span<const uint8_t> data) {
    return m_instance->write(lba, count, data);
}

block::Status Disk::do_flush() {
    return m_instance->flush();
}

bool Disk::do_present() const {
    return m_instance != nullptr && m_instance->present();
}

bool Disk::do_queue_stats(QueueStats& out) const {
    if (m_instance == nullptr) {
        return false;
    }
    out = m_instance->queue_stats();
    return true;
}

// ---- The device ------------------------------------------------------------------------

vio::TransportStatus Instance::start_queue() {
    m_transport.select(0);
    m_transport.set_queue_size(m_queue_size);
    m_transport.set_queue_rings(m_queue.desc_bus(), m_queue.avail_bus(), m_queue.used_bus());
    if (m_interrupt == InterruptKind::kMsiX) {
        // MSI-X entry 0 (pci/interrupts.hpp) for the queue; configuration
        // changes raise nothing.
        if (!m_transport.set_config_vector(vio::kNoVector) || !m_transport.set_queue_vector(0)) {
            return vio::TransportStatus::kVectorRefused;
        }
    }
    if (!m_transport.bind_notify(0)) {
        return vio::TransportStatus::kBadCapability;
    }
    m_transport.enable_queue();
    m_transport.add_status(vio::kStatusDriverOk);
    if ((m_transport.status() & vio::kStatusNeedsReset) != 0) {
        return vio::TransportStatus::kFeaturesRefused;
    }
    return vio::TransportStatus::kOk;
}

void Instance::log_features() {
    lib::FixedString<160> line;
    line.append("virtio features accepted:");
    for (uint32_t bit = 0; bit < 64; ++bit) {
        if ((m_accepted & vio::feature(bit)) != 0) {
            const lib::StringView name = vio::block_feature_name(bit);
            line.append(" ");
            if (name.empty()) {
                line.append_format("bit%u", bit);
            } else {
                line.append(name);
            }
        }
    }
    line.append_format("; offered 0x%X", m_offered);
    m_device->log_line(line.view());
}

void Instance::describe(lib::FixedString<kMaxStatus>& text, lib::StringView tail) const {
    const uint64_t mib = (m_sectors << block::sector_shift(m_sector_size)) >> 20;
    text.format("%s %u MiB%s, %s", m_name, mib, m_read_only ? lib::StringView{" ro"} : "",
                interrupt_kind_name(m_interrupt));
    if (m_interrupt != InterruptKind::kNone) {
        text.append_format(" 0x%02X", m_device->interrupt_vector());
    }
    text.append_format(", %ux%u KiB slots", m_slots, m_chunk >> 10);
    text.append(tail);
}

Status Instance::attach() {
    PciDevice& device = *m_device;
    lib::FixedString<kMaxStatus> text;
    lib::FixedString<160> line;

    const vio::TransportStatus found = m_transport.init(device);
    if (found != vio::TransportStatus::kOk) {
        text.format("virtio: %s", vio::transport_status_name(found));
        return fail(found == vio::TransportStatus::kNoResources ? Status::kNoResources
                                                                : Status::kNotSupported,
                    text.view());
    }
    const vio::PciTransport::Layout& layout = m_transport.layout();
    line.format("virtio 1.x PCI transport: common BAR%u at 0x%X, notify BAR%u (x%u), ISR BAR%u, "
                "device BAR%u",
                layout.m_common_bar, layout.m_common_bus, layout.m_notify_bar,
                layout.m_notify_multiplier, layout.m_isr_bar, layout.m_device_bar);
    device.log_line(line.view());

    // 3.1.1: reset, ACKNOWLEDGE, DRIVER, features, FEATURES_OK.
    if (m_transport.reset(kResetTimeoutMs) != vio::TransportStatus::kOk) {
        return fail(Status::kTimeout, "virtio: the device did not reset");
    }
    const vio::TransportStatus negotiated = m_transport.negotiate(
        vio::kBlkWanted | vio::kTransportWanted, vio::kTransportRequired, m_offered, m_accepted);
    if (negotiated != vio::TransportStatus::kOk) {
        text.format("virtio: %s (offered 0x%X)", vio::transport_status_name(negotiated),
                    m_offered);
        return fail(Status::kNotSupported, text.view());
    }
    log_features();

    // The device configuration (5.2.4).
    if (m_transport.device_config_size() < vio::kBlkConfigMinSize) {
        m_transport.add_status(vio::kStatusFailed);
        return fail(Status::kNotSupported, "virtio-blk: device configuration too short");
    }
    const uint64_t capacity = m_transport.read_config64(vio::kBlkConfigCapacity);
    if ((m_accepted & vio::kBlkBlockSize) != 0) {
        m_sector_size = m_transport.read_config32(vio::kBlkConfigBlockSize);
    }
    if (!block::is_valid_sector_size(m_sector_size)) {
        m_transport.add_status(vio::kStatusFailed);
        text.format("virtio-blk: block size %u not supported", m_sector_size);
        return fail(Status::kNotSupported, text.view());
    }
    const uint32_t shift = block::sector_shift(m_sector_size);
    m_sectors = capacity >> (shift - vio::kBlkSectorShift);
    if (m_sectors == 0 || m_sectors > block::kMaxSectorCount) {
        m_transport.add_status(vio::kStatusFailed);
        text.format("virtio-blk: capacity of %u sectors not usable", capacity);
        return fail(Status::kNotSupported, text.view());
    }
    // One data descriptor of at most one chunk: SIZE_MAX may make it smaller.
    uint32_t size_max = 0;
    if ((m_accepted & vio::kBlkSizeMax) != 0) {
        size_max = m_transport.read_config32(vio::kBlkConfigSizeMax);
        if (size_max != 0 && size_max < m_chunk) {
            m_chunk = size_max & ~(m_sector_size - 1);
        }
    }
    if ((m_accepted & vio::kBlkSegMax) != 0 &&
        m_transport.read_config32(vio::kBlkConfigSegMax) == 0) {
        m_transport.add_status(vio::kStatusFailed);
        return fail(Status::kNotSupported, "virtio-blk: SEG_MAX 0: no data segment allowed");
    }
    if (m_chunk < m_sector_size) {
        m_transport.add_status(vio::kStatusFailed);
        text.format("virtio-blk: SIZE_MAX %u is below one sector", size_max);
        return fail(Status::kNotSupported, text.view());
    }
    m_read_only = (m_accepted & vio::kBlkReadOnly) != 0;
    m_flush = (m_accepted & vio::kBlkFlush) != 0;

    // Virtqueue 0: its size the device's maximum, up to kMaxQueueEntries.
    if (m_transport.queue_count() == 0) {
        m_transport.add_status(vio::kStatusFailed);
        return fail(Status::kNotSupported, "virtio-blk: the device has no virtqueue");
    }
    m_transport.select(0);
    const uint16_t maximum = m_transport.queue_max_size();
    uint16_t size = kMaxQueueEntries;
    while (size > maximum && size > 1) {
        size = static_cast<uint16_t>(size >> 1);
    }
    if (maximum < kDescriptorsPerSlot || size < kDescriptorsPerSlot) {
        m_transport.add_status(vio::kStatusFailed);
        text.format("virtio-blk: virtqueue 0 has %u entries, at least 3 needed", maximum);
        return fail(Status::kNotSupported, text.view());
    }
    m_queue_size = size;
    m_slots = size / kDescriptorsPerSlot < kSlots ? size / kDescriptorsPerSlot : kSlots;

    // DMA memory below 4 GiB: rings, request headers, bounce buffers.
    if (device.allocate_dma(vio::queue_layout(size).m_bytes, m_rings) != Status::kOk ||
        device.allocate_dma(m_slots * kHeaderStride, m_headers) != Status::kOk ||
        device.allocate_dma(m_slots * size_t{m_chunk}, m_pool) != Status::kOk) {
        m_transport.add_status(vio::kStatusFailed);
        return fail(Status::kNoResources, "virtio-blk: no DMA memory");
    }
    m_queue.init(m_rings.m_bytes, m_rings.m_bus_address, size);

    // The interrupt: MSI-X entry 0, else INTx; without either the waits poll.
    if (device.request_interrupt(&on_interrupt, this, InterruptKind::kMsiX, m_interrupt) !=
        Status::kOk) {
        m_interrupt = InterruptKind::kNone;
    }
    device.set_bus_master(true);
    if (const vio::TransportStatus started = start_queue();
        started != vio::TransportStatus::kOk) {
        abandon();
        text.format("virtio-blk: virtqueue 0: %s", vio::transport_status_name(started));
        return fail(Status::kDeviceError, text.view());
    }
    m_live = true;
    m_requests.init(*this, device, m_pool, m_slots, m_chunk, m_sector_size, kRequestTimeoutMs);

    // The serial, by GET_ID (polled at boot): 20 bytes, NUL-padded.
    uint8_t id[vio::kBlkIdBytes] = {};
    const block::Status got = m_requests.command(kCommandGetId, lib::Span<uint8_t>{id}, kGetIdTimeoutMs);
    size_t length = 0;
    if (got == block::Status::kOk) {
        for (size_t i = 0; i < vio::kBlkIdBytes && id[i] != 0; ++i) {
            m_serial[length++] = (id[i] >= 0x20 && id[i] < 0x7F) ? static_cast<char>(id[i]) : '?';
        }
    }
    m_serial[length] = '\0';
    lib::FixedString<sizeof(m_model) - 1> model;
    model.append("VirtIO disk");
    if (length != 0) {
        model.append_format(" %s", lib::StringView{m_serial});
    }
    for (size_t i = 0; i < model.view().size(); ++i) {
        m_model[i] = model.view()[i];
    }
    m_model[model.view().size()] = '\0';

    line.format("virtqueue 0: %u entries (device maximum %u), rings at 0x%X; %u slots of %u KiB; "
                "%s",
                size, maximum, m_rings.m_bus_address, m_slots, m_chunk >> 10,
                interrupt_kind_name(m_interrupt));
    if (m_interrupt != InterruptKind::kNone) {
        line.append_format(" vector 0x%02X", device.interrupt_vector());
    } else {
        line.append(" not available: completions are polled");
    }
    device.log_line(line.view());

    lib::StringView name;
    if (const Status added = device.add_disk(m_disk, name); added != Status::kOk) {
        abandon();
        return fail(added, "virtio-blk: the disk could not be registered");
    }
    m_name = name;
    line.format("%s: %u sectors of %u bytes (%u MiB)%s%s, serial \"%s\" (GET_ID %s)", name,
                m_sectors, m_sector_size, (m_sectors << shift) >> 20,
                m_read_only ? lib::StringView{", read-only"} : "",
                m_flush ? lib::StringView{", write cache with FLUSH"} : "",
                lib::StringView{m_serial}, block::status_name(got));
    device.log_line(line.view());
    describe(text, "");
    device.set_status(text.view());
    return Status::kOk;
}

Status Instance::start() {
    // One sector through the queue, now that interrupts are on: was it the
    // interrupt that brought it back? start() runs under the device manager's
    // lock, one at a time, so one buffer serves every instance.
    const QueueStats before = m_requests.stats();
    const block::Status status =
        m_requests.read(0, 1, lib::Span<uint8_t>{probe_sector, m_sector_size});
    const QueueStats after = m_requests.stats();
    lib::FixedString<kMaxStatus> text;
    if (status != block::Status::kOk) {
        // Short, so that the reason fits the status line.
        text.format("%s %u MiB: test read failed: %s", m_name,
                    (m_sectors << block::sector_shift(m_sector_size)) >> 20,
                    block::status_name(status));
        m_device->set_status(text.view());
        return Status::kDeviceError;
    }
    const bool by_interrupt = after.m_by_interrupt > before.m_by_interrupt;
    describe(text, m_interrupt == InterruptKind::kNone ? lib::StringView{"; polled I/O"}
                   : by_interrupt                      ? lib::StringView{"; IRQ I/O ok"}
                                                       : lib::StringView{"; IRQ lost, polled"});
    m_device->set_status(text.view());
    return Status::kOk;
}

Status Instance::detach() {
    PciDevice& device = *m_device;
    if (device.remove_disks() != Status::kOk) {
        lib::FixedString<kMaxStatus> text;
        describe(text, "; in use, unmount");
        device.set_status(text.view());
        return Status::kBusy;
    }
    // The disk is gone from the registry: no request can come any more.
    m_live = false;
    static_cast<void>(m_transport.reset(kResetTimeoutMs));
    device.release_interrupt();
    device.set_bus_master(false);
    DmaBuffer* const buffers[] = {&m_pool, &m_headers, &m_rings};
    for (DmaBuffer* buffer : buffers) {
        if (!buffer->m_bytes.empty()) {
            device.free_dma(*buffer);
        }
    }
    device.set_status("detached: disk unregistered, device reset, interrupt released");
    unbind();
    return Status::kOk;
}

void Instance::abandon() {
    m_live = false;
    if (m_transport.ready()) {
        static_cast<void>(m_transport.reset(kResetTimeoutMs));
        m_transport.add_status(vio::kStatusFailed);
    }
    m_requests.clear();
}

bool Instance::issue(size_t slot, const SlotRequest& request) {
    if (!m_live) {
        return false;
    }
    uint8_t* const area = m_headers.m_bytes.data() + slot * kHeaderStride;
    const uint64_t area_bus = m_headers.m_bus_address + slot * kHeaderStride;
    auto* const header = reinterpret_cast<RequestHeader*>(area);
    const uint32_t shift = block::sector_shift(m_sector_size);
    switch (request.m_op) {
    case Op::kRead:
        *header = RequestHeader{vio::kBlkTypeIn, 0, vio::blk_header_sector(request.m_lba, shift)};
        break;
    case Op::kWrite:
        *header = RequestHeader{vio::kBlkTypeOut, 0, vio::blk_header_sector(request.m_lba, shift)};
        break;
    case Op::kFlush:
        *header = RequestHeader{vio::kBlkTypeFlush, 0, 0};
        break;
    case Op::kCommand:
        *header = RequestHeader{vio::kBlkTypeGetId, 0, 0};
        break;
    }
    area[kStatusOffset] = kStatusUnset;
    const auto head = static_cast<uint16_t>(slot * kDescriptorsPerSlot);
    const auto data = static_cast<uint16_t>(head + 1);
    const auto status = static_cast<uint16_t>(head + 2);
    if (request.m_op == Op::kFlush) {
        m_queue.set_descriptor(head, area_bus, vio::kBlkHeaderBytes, vio::kDescNext, status);
    } else {
        m_queue.set_descriptor(head, area_bus, vio::kBlkHeaderBytes, vio::kDescNext, data);
        const uint16_t direction = request.m_op == Op::kWrite ? 0 : vio::kDescWrite;
        m_queue.set_descriptor(data, request.m_bus, request.m_bytes,
                               static_cast<uint16_t>(vio::kDescNext | direction), status);
    }
    m_queue.set_descriptor(status, area_bus + kStatusOffset, 1, vio::kDescWrite, 0);
    m_slot_info[slot] = SlotInfo{request.m_op, request.m_bytes};
    m_queue.publish(head);
    m_transport.notify(0);
    return true;
}

void Instance::reap() {
    uint32_t head = 0;
    uint32_t written = 0;
    while (m_queue.next_used(head, written)) {
        // The device's word is checked: a chain head this driver has in flight.
        const size_t slot = head / kDescriptorsPerSlot;
        if (head % kDescriptorsPerSlot != 0 || slot >= m_slots || !m_requests.in_flight(slot)) {
            ++m_bad_ids;
            continue;
        }
        const uint8_t status =
            __atomic_load_n(&m_headers.m_bytes.data()[slot * kHeaderStride + kStatusOffset],
                            __ATOMIC_RELAXED);
        block::Status result = block::Status::kIoError;  // IOERR, UNSUPP, or never written
        if (status == vio::kBlkStatusOk) {
            const SlotInfo& info = m_slot_info[slot];
            // A read must have filled its buffer: data plus the status byte.
            const bool short_read = info.m_op == Op::kRead && written < info.m_bytes + 1;
            result = short_read ? block::Status::kIoError : block::Status::kOk;
        }
        m_requests.complete(slot, result);
    }
}

bool Instance::recover(block::Status reason) {
    ++m_resets;
    m_live = false;
    lib::FixedString<120> line;
    line.format("%s: device reset after %s (reset %u); %u chains outstanding", m_name,
                block::status_name(reason), m_resets, m_queue.outstanding());
    m_device->log_line(line.view());
    // A reset makes the device forget the queue and touch none of its memory
    // (2.1.2); then the same setup as at attach, with the same memory.
    if (m_transport.reset(kResetTimeoutMs) != vio::TransportStatus::kOk) {
        line.format("%s: the device did not reset: offline", m_name);
        m_device->log_line(line.view());
        return false;
    }
    m_queue.reset();
    vio::Features offered = 0;
    vio::Features accepted = 0;
    if (m_transport.negotiate(vio::kBlkWanted | vio::kTransportWanted, vio::kTransportRequired,
                              offered, accepted) != vio::TransportStatus::kOk ||
        accepted != m_accepted || start_queue() != vio::TransportStatus::kOk) {
        m_transport.add_status(vio::kStatusFailed);
        return false;
    }
    m_live = true;
    return true;
}

// ---- The driver ------------------------------------------------------------------------

class VirtioBlockDriver final : public Driver {
public:
    constexpr VirtioBlockDriver()
        : Driver("virtio-blk", "VirtIO block device (modern PCI transport)", DeviceClass::kStorage,
                 lib::Span<const PciMatch>{kMatches}) {}

    Status attach(PciDevice& device) override {
        const PciIdentity& id = device.identity();
        if (vio::device_type(id.m_device, id.m_subsystem) != vio::kTypeBlock) {
            device.set_status("virtio: not a block device");
            return Status::kNotSupported;
        }
        Instance* in = instance_for(device);
        if (in == nullptr) {
            return Status::kNoResources;
        }
        in->begin(device);
        const Status status = in->attach();
        if (status != Status::kOk) {
            in->abandon();
            in->unbind();  // the manager gives back the interrupt and the memory
        }
        return status;
    }

    [[nodiscard]] bool has_start() const override { return true; }

    Status start(PciDevice& device) override {
        Instance* in = bound(device);
        return in != nullptr ? in->start() : Status::kNotSupported;
    }

    [[nodiscard]] bool can_detach() const override { return true; }

    Status detach(PciDevice& device) override {
        Instance* in = bound(device);
        return in != nullptr ? in->detach() : Status::kNotSupported;
    }

private:
    // The instance that served `device` before (so that its disk keeps its
    // object and name), else one never used, else any free one.
    [[nodiscard]] Instance* instance_for(const PciDevice& device) {
        for (Instance& in : m_instances) {
            if (!in.bound() && in.last_device() == &device) {
                return &in;
            }
        }
        for (Instance& in : m_instances) {
            if (!in.bound() && in.last_device() == nullptr) {
                return &in;
            }
        }
        for (Instance& in : m_instances) {
            if (!in.bound()) {
                return &in;
            }
        }
        return nullptr;
    }

    [[nodiscard]] Instance* bound(const PciDevice& device) {
        for (Instance& in : m_instances) {
            if (in.device() == &device) {
                return &in;
            }
        }
        return nullptr;
    }

    Instance m_instances[kMaxInstances] = {};
};

constinit VirtioBlockDriver the_driver;

}  // namespace

Driver& driver() {
    return the_driver;
}

}  // namespace valk::drivers::virtio_blk
