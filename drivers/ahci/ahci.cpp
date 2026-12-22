// The AHCI driver (ROADMAP 11.8-11.9, include/drivers/ahci.hpp).

#include "drivers/ahci.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/mmio.hpp"
#include "drivers/ata_identify.hpp"
#include "drivers/block_device.hpp"
#include "drivers/driver.hpp"
#include "drivers/request_queue.hpp"
#include "lib/bytes.hpp"
#include "lib/fixed_string.hpp"
#include "lib/new.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::drivers::ahci {

namespace {

using block::Op;
using block::QueueStats;
using block::RequestQueue;
using block::SlotRequest;

constexpr PciMatch kMatches[] = {{kAny, kAny, 0x01, 0x06, 0x01}};  // SATA, AHCI 1.0

constexpr size_t kMaxControllers = 4;
constexpr size_t kMaxPorts = 8;  // ports with a device, per controller
constexpr uint32_t kNoPort = 0xFF;
constexpr size_t kSlots = RequestQueue::kMaxSlots;
constexpr uint32_t kChunkBytes = 16 * 1024;
constexpr uint32_t kCommandTimeoutMs = 8000;
constexpr uint32_t kFlushTimeoutMs = 30'000;
constexpr uint32_t kIdentifyTimeoutMs = 5000;
constexpr uint32_t kHbaResetTimeoutMs = 1000;  // 10.4.3: HR clears within 1 s
constexpr uint32_t kStopTimeoutMs = 500;       // 10.1.2: CR and FR clear within 500 ms
constexpr uint32_t kLinkTimeoutMs = 200;
constexpr uint32_t kReadyTimeoutMs = 5000;
constexpr uint32_t kComresetHoldMs = 2;        // DET=1 for at least 1 ms (10.4.2)
constexpr uint32_t kHandoffTimeoutMs = 25;     // 10.6.3: BOS clears within 25 ms
constexpr uint32_t kBiosBusyTimeoutMs = 2000;  // then BB within 2 s
constexpr uint8_t kCommandIdentify = 1;
constexpr size_t kMaxStatus = 63;

// A port's control page: the command list, the received FIS, the tables.
constexpr size_t kControlBytes = 4096;
constexpr size_t kFisOffset = 0x400;
constexpr size_t kTablesOffset = 0x800;
constexpr size_t kTableStride = 0x100;  // 128-byte aligned; header + one PRD entry
static_assert(kFisOffset >= kCommandListBytes && kFisOffset % kReceivedFisBytes == 0);
static_assert(kTablesOffset >= kFisOffset + kReceivedFisBytes);
static_assert(kTablesOffset + kSlots * kTableStride <= kControlBytes);
static_assert(kCommandTableHeader + kPrdEntryBytes <= kTableStride && kTableStride % 128 == 0);
static_assert(kChunkBytes <= kPrdMaxBytes, "a chunk is one PRD entry");

struct CommandHeader {
    uint32_t m_flags;
    uint32_t m_prdbc;
    uint32_t m_ctba;
    uint32_t m_ctbau;
    uint32_t m_reserved[4];
};
static_assert(sizeof(CommandHeader) == kCommandHeaderBytes, "the command header is 32 bytes");

struct PrdEntry {
    uint32_t m_dba;
    uint32_t m_dbau;
    uint32_t m_reserved;
    uint32_t m_dbc;
};
static_assert(sizeof(PrdEntry) == kPrdEntryBytes, "a PRD entry is 16 bytes");

// Waits for (register & mask) == value.
struct RegisterWait {
    const arch::MmioWindow* m_window = nullptr;
    size_t m_offset = 0;
    uint32_t m_mask = 0;
    uint32_t m_value = 0;
};

[[nodiscard]] bool register_matches(void* context) {
    const RegisterWait& w = *static_cast<const RegisterWait*>(context);
    return (w.m_window->read32(w.m_offset) & w.m_mask) == w.m_value;
}

[[nodiscard]] bool never(void*) {
    return false;
}

[[nodiscard]] bool wait_register(PciDevice& device, const arch::MmioWindow& window, size_t offset,
                                 uint32_t mask, uint32_t value, uint32_t timeout_ms) {
    RegisterWait wait{&window, offset, mask, value};
    return device.wait_until(&register_matches, &wait, timeout_ms);
}

// A delay that works at boot and in a thread alike.
void pause_ms(PciDevice& device, uint32_t ms) {
    static_cast<void>(device.wait_until(&never, nullptr, ms));
}

[[nodiscard]] constexpr uint32_t low(uint64_t value) {
    return static_cast<uint32_t>(value);
}

[[nodiscard]] constexpr uint32_t high(uint64_t value) {
    return static_cast<uint32_t>(value >> 32);
}

class Controller;
class Port;

class Disk final : public block::BlockDevice {
public:
    constexpr Disk() = default;
    void bind(Port& port) { m_port = &port; }

private:
    [[nodiscard]] block::Status do_init(block::Info& info) override;
    [[nodiscard]] block::Status do_read(uint64_t lba, uint32_t count,
                                        lib::Span<uint8_t> buffer) override;
    [[nodiscard]] block::Status do_write(uint64_t lba, uint32_t count,
                                         lib::Span<const uint8_t> data) override;
    [[nodiscard]] block::Status do_flush() override;
    [[nodiscard]] bool do_present() const override;
    [[nodiscard]] bool do_queue_stats(QueueStats& out) const override;

    Port* m_port = nullptr;
};

enum class Found : uint8_t {
    kNothing,  // no device (DET 0)
    kNoLink,   // a device without communication, or the link stayed down
    kAta,      // an ATA disk, ready
    kOther,    // ATAPI, a port multiplier, ...: left alone
    kFailed,   // the port could not be stopped, or no memory
};

class Port final : public block::QueueBackend {
public:
    constexpr Port() = default;

    [[nodiscard]] bool used() const { return m_controller != nullptr; }
    [[nodiscard]] uint32_t index() const { return m_index; }
    [[nodiscard]] uint32_t last_index() const { return m_last_index; }
    [[nodiscard]] Disk& disk() { return m_disk; }
    [[nodiscard]] Signature kind() const { return m_kind; }
    [[nodiscard]] uint32_t signature() const { return m_signature; }
    [[nodiscard]] uint32_t detection() const { return m_detection; }
    [[nodiscard]] bool live() const { return m_live; }
    [[nodiscard]] lib::StringView name() const { return m_name; }
    void set_name(lib::StringView name) { m_name = name; }
    [[nodiscard]] const ata::Identity& identity() const { return m_identity; }
    [[nodiscard]] uint64_t sectors() const { return m_sectors; }
    [[nodiscard]] uint32_t sector_size() const { return m_sector_size; }
    [[nodiscard]] bool lba48() const { return m_lba48; }
    [[nodiscard]] QueueStats stats() const { return m_requests.stats(); }

    void begin(Controller& controller, uint32_t index, const arch::MmioWindow& registers);
    // Back to the pool; the port index is remembered for a later attach.
    void end() {
        m_requests.clear();
        m_control = DmaBuffer{};
        m_pool = DmaBuffer{};
        m_live = false;
        m_controller = nullptr;
    }

    [[nodiscard]] Found probe();
    [[nodiscard]] bool start();
    [[nodiscard]] block::Status identify(lib::FixedString<kMaxStatus>& problem);
    // The port stopped and its memory given back.
    void shutdown();

    // The controller's interrupt handler, for this port.
    void interrupt() { m_requests.interrupt(); }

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
    [[nodiscard]] bool present() const { return m_requests.ready() && !m_requests.offline(); }
    void fill_info(block::Info& info) const;

    // The last error the port reported, for the log and the status line.
    struct Error {
        uint32_t m_is = 0;
        uint32_t m_tfd = 0;
        uint32_t m_serr = 0;
        uint32_t m_slot = 0;
    };
    [[nodiscard]] Error last_error() const { return m_error; }
    [[nodiscard]] uint64_t resets() const { return m_resets; }

private:
    [[nodiscard]] uint32_t read(size_t offset) const { return m_registers.read32(offset); }
    void write(size_t offset, uint32_t value) const { m_registers.write32(offset, value); }
    [[nodiscard]] PciDevice& device() const;
    // ST and FRE off, waiting for CR and FR: the port touches no memory then.
    [[nodiscard]] bool stop();
    // COMRESET, then the link and a device that is not busy.
    [[nodiscard]] bool comreset();
    void ack_hba() const;

    Controller* m_controller = nullptr;
    uint32_t m_index = 0;
    uint32_t m_last_index = kNoPort;
    arch::MmioWindow m_registers;
    DmaBuffer m_control;
    DmaBuffer m_pool;
    RequestQueue m_requests;
    Signature m_kind = Signature::kUnknown;
    uint32_t m_signature = 0;
    uint32_t m_detection = 0;
    bool m_live = false;  // ST set, commands may be issued
    bool m_link_lost = false;
    bool m_lba48 = false;
    bool m_flush = false;
    bool m_flush_ext = false;
    uint64_t m_sectors = 0;
    uint32_t m_sector_size = 512;
    uint64_t m_resets = 0;
    Error m_error;
    lib::StringView m_name;
    uint16_t m_words[ata::kIdentifyWords] = {};
    ata::Identity m_identity;
    Disk m_disk;
};

void on_interrupt(void* context);

class Controller {
public:
    constexpr Controller() = default;

    [[nodiscard]] bool bound() const { return m_device != nullptr; }
    [[nodiscard]] PciDevice* device() const { return m_device; }
    [[nodiscard]] const PciDevice* last_device() const { return m_last_device; }
    [[nodiscard]] const arch::MmioWindow& abar() const { return m_abar; }
    [[nodiscard]] uint32_t cap() const { return m_cap; }
    [[nodiscard]] size_t slots() const { return m_slots; }
    [[nodiscard]] bool has_interrupt() const { return m_interrupt != InterruptKind::kNone; }

    // Not bound any more (after abandon() or a detach); the device it served
    // is remembered, and so are the ports' disk objects.
    void unbind() {
        m_device = nullptr;
        m_abar = arch::MmioWindow{};
        m_interrupt = InterruptKind::kNone;
    }

    void begin(PciDevice& device) {
        m_device = &device;
        m_last_device = &device;
        m_abar = arch::MmioWindow{};
        m_cap = 0;
        m_cap2 = 0;
        m_pi = 0;
        m_version = 0;
        m_slots = 0;
        m_interrupt = InterruptKind::kNone;
        m_empty = 0;
        m_other = 0;
    }

    [[nodiscard]] Status attach();
    [[nodiscard]] Status start();
    [[nodiscard]] Status detach();
    // After a failed attach(): every port stopped, the HBA's interrupts off.
    void abandon();

    // Whether the HBA can reach `buffer` (S64A, or below 4 GiB).
    [[nodiscard]] bool addressable(const DmaBuffer& buffer) const {
        return (m_cap & kCapS64a) != 0 ||
               buffer.m_bus_address + buffer.m_bytes.size() <= (uint64_t{1} << 32);
    }

    void interrupt();

private:
    [[nodiscard]] uint32_t read(size_t offset) const { return m_abar.read32(offset); }
    void write(size_t offset, uint32_t value) const { m_abar.write32(offset, value); }
    [[nodiscard]] Port* port_for(uint32_t index);
    void handoff();
    void describe(lib::FixedString<kMaxStatus>& text, lib::StringView tail) const;

    PciDevice* m_device = nullptr;
    PciDevice* m_last_device = nullptr;
    arch::MmioWindow m_abar;
    uint64_t m_abar_bus = 0;
    uint32_t m_cap = 0;
    uint32_t m_cap2 = 0;
    uint32_t m_pi = 0;
    uint32_t m_version = 0;
    size_t m_slots = 0;
    InterruptKind m_interrupt = InterruptKind::kNone;
    uint32_t m_empty = 0;  // ports without a device
    uint32_t m_other = 0;  // ports with a device left alone
    Port m_ports[kMaxPorts] = {};
};

void on_interrupt(void* context) {
    static_cast<Controller*>(context)->interrupt();
}

// ---- The disk --------------------------------------------------------------------------

block::Status Disk::do_init(block::Info& info) {
    if (m_port == nullptr || !m_port->present()) {
        return block::Status::kNotPresent;
    }
    m_port->fill_info(info);
    return block::Status::kOk;
}

block::Status Disk::do_read(uint64_t lba, uint32_t count, lib::Span<uint8_t> buffer) {
    return m_port->read(lba, count, buffer);
}

block::Status Disk::do_write(uint64_t lba, uint32_t count, lib::Span<const uint8_t> data) {
    return m_port->write(lba, count, data);
}

block::Status Disk::do_flush() {
    return m_port->flush();
}

bool Disk::do_present() const {
    return m_port != nullptr && m_port->present();
}

bool Disk::do_queue_stats(QueueStats& out) const {
    if (m_port == nullptr) {
        return false;
    }
    out = m_port->stats();
    return true;
}

// ---- A port ----------------------------------------------------------------------------

PciDevice& Port::device() const {
    return *m_controller->device();
}

void Port::begin(Controller& controller, uint32_t index, const arch::MmioWindow& registers) {
    m_controller = &controller;
    m_index = index;
    m_last_index = index;
    m_registers = registers;
    m_control = DmaBuffer{};
    m_pool = DmaBuffer{};
    m_requests.clear();
    m_kind = Signature::kUnknown;
    m_signature = 0;
    m_detection = 0;
    m_live = false;
    m_link_lost = false;
    m_lba48 = false;
    m_flush = false;
    m_flush_ext = false;
    m_sectors = 0;
    m_sector_size = 512;
    m_resets = 0;
    m_error = Error{};
    m_name = {};
    memset(m_words, 0, sizeof(m_words));
    m_identity = ata::Identity{};
    new (&m_disk) Disk{};
    m_disk.bind(*this);
}

void Port::ack_hba() const {
    m_controller->abar().write32(kIs, 1u << m_index);
}

bool Port::stop() {
    PciDevice& d = device();
    const uint32_t cmd = read(kPxCmd);
    if ((cmd & kCmdStart) != 0) {
        write(kPxCmd, cmd & ~kCmdStart);
    }
    if (!wait_register(d, m_registers, kPxCmd, kCmdListRunning, 0, kStopTimeoutMs)) {
        return false;
    }
    const uint32_t now = read(kPxCmd);
    if ((now & kCmdFisReceive) != 0) {
        write(kPxCmd, now & ~kCmdFisReceive);
    }
    return wait_register(d, m_registers, kPxCmd, kCmdFisRunning, 0, kStopTimeoutMs);
}

bool Port::comreset() {
    PciDevice& d = device();
    const uint32_t sctl = read(kPxSctl) & ~kSctlDetMask;
    write(kPxSctl, sctl | kSctlComreset);
    pause_ms(d, kComresetHoldMs);
    write(kPxSctl, sctl);
    if (!wait_register(d, m_registers, kPxSsts, kSctlDetMask, kDetPresent, kLinkTimeoutMs)) {
        m_detection = ssts_detection(read(kPxSsts));
        return false;
    }
    write(kPxSerr, 0xFFFF'FFFFu);
    return wait_register(d, m_registers, kPxTfd, kTfdBusy | kTfdDrq, 0, kReadyTimeoutMs);
}

Found Port::probe() {
    PciDevice& d = device();
    if (!stop()) {
        return Found::kFailed;
    }
    if ((m_controller->cap() & kCapSss) != 0) {
        write(kPxCmd, read(kPxCmd) | kCmdSpinUp | kCmdPowerOn);
    }
    if (!wait_register(d, m_registers, kPxSsts, kSctlDetMask, kDetPresent, kLinkTimeoutMs)) {
        m_detection = ssts_detection(read(kPxSsts));
        return m_detection == kDetNone ? Found::kNothing : Found::kNoLink;
    }
    m_detection = kDetPresent;
    // The command list, the received-FIS area and the command tables, which the
    // HBA reads and writes by DMA.
    if (d.allocate_dma(kControlBytes, m_control) != Status::kOk ||
        !m_controller->addressable(m_control)) {
        return Found::kFailed;
    }
    const uint64_t list = m_control.m_bus_address;
    const uint64_t fis = m_control.m_bus_address + kFisOffset;
    write(kPxClb, low(list));
    write(kPxClbu, high(list));
    write(kPxFb, low(fis));
    write(kPxFbu, high(fis));
    write(kPxSerr, 0xFFFF'FFFFu);
    write(kPxIs, 0xFFFF'FFFFu);
    write(kPxCmd, read(kPxCmd) | kCmdFisReceive);
    // The device ready (BSY and DRQ clear); one COMRESET if it stays busy.
    if (!wait_register(d, m_registers, kPxTfd, kTfdBusy | kTfdDrq, 0, kReadyTimeoutMs) &&
        !comreset()) {
        static_cast<void>(stop());
        d.free_dma(m_control);
        return Found::kNoLink;
    }
    m_signature = read(kPxSig);
    m_kind = classify(m_signature);
    if (m_kind != Signature::kAta) {
        // Not this driver's: the port goes back to idle, its memory too.
        static_cast<void>(stop());
        d.free_dma(m_control);
        return Found::kOther;
    }
    return Found::kAta;
}

bool Port::start() {
    PciDevice& d = device();
    const size_t slots = m_controller->slots();
    if (d.allocate_dma(slots * size_t{kChunkBytes}, m_pool) != Status::kOk ||
        !m_controller->addressable(m_pool)) {
        return false;
    }
    m_requests.init(*this, d, m_pool, slots, kChunkBytes, 512, kCommandTimeoutMs);
    write(kPxIs, 0xFFFF'FFFFu);
    write(kPxIe, kIsEnabled);
    write(kPxCmd, read(kPxCmd) | kCmdStart);
    m_live = true;
    return true;
}

block::Status Port::identify(lib::FixedString<kMaxStatus>& problem) {
    const block::Status status = m_requests.command(
        kCommandIdentify,
        lib::Span<uint8_t>{reinterpret_cast<uint8_t*>(m_words), sizeof(m_words)},
        kIdentifyTimeoutMs);
    if (status != block::Status::kOk) {
        problem.format("IDENTIFY DEVICE: %s", block::status_name(status));
        return status;
    }
    m_identity = ata::parse_identify(m_words);
    const ata::Identity& id = m_identity;
    m_lba48 = id.m_lba48 && id.m_lba48_sectors != 0;
    m_sectors = m_lba48 ? id.m_lba48_sectors : id.m_lba28_sectors;
    if (!id.m_ata || id.m_incomplete) {
        problem.append("IDENTIFY: not a complete ATA identity");
        return block::Status::kNotPresent;
    }
    if (!id.m_lba || !id.m_dma) {
        problem.format("disk without %s: not supported", id.m_lba ? "DMA" : "LBA");
        return block::Status::kNotPresent;
    }
    if (!block::is_valid_sector_size(id.m_logical_sector_size) || m_sectors == 0 ||
        m_sectors > block::kMaxSectorCount) {
        problem.format("geometry %u x %u B not supported", m_sectors, id.m_logical_sector_size);
        return block::Status::kBadGeometry;
    }
    m_flush = id.m_flush_cache;
    m_flush_ext = m_lba48 && (m_words[83] & (1u << 13)) != 0;  // FLUSH CACHE EXT
    if (id.m_logical_sector_size != m_sector_size) {
        m_sector_size = id.m_logical_sector_size;
        m_requests.init(*this, device(), m_pool, m_controller->slots(), kChunkBytes,
                        m_sector_size, kCommandTimeoutMs);
    }
    return block::Status::kOk;
}

void Port::shutdown() {
    PciDevice& d = device();
    m_live = false;
    write(kPxIe, 0);
    static_cast<void>(stop());
    write(kPxIs, 0xFFFF'FFFFu);
    if (!m_pool.m_bytes.empty()) {
        d.free_dma(m_pool);
    }
    if (!m_control.m_bytes.empty()) {
        d.free_dma(m_control);
    }
    end();
}

void Port::fill_info(block::Info& info) const {
    info.m_kind = block::Kind::kAhci;
    info.m_model = lib::StringView{m_identity.m_model};
    info.m_geometry = block::Geometry{m_sector_size, m_sectors};
    info.m_capabilities = block::kCapabilityRead | block::kCapabilityWrite |
                          block::kCapabilityDma | (m_flush ? block::kCapabilityFlush : 0);
    if (m_controller != nullptr && m_controller->has_interrupt()) {
        info.m_capabilities |= block::kCapabilityInterrupts;
    }
}

bool Port::issue(size_t slot, const SlotRequest& request) {
    if (!m_live) {
        return false;
    }
    uint8_t* const control = m_control.m_bytes.data();
    uint8_t* const table = control + kTablesOffset + slot * kTableStride;
    const uint64_t table_bus = m_control.m_bus_address + kTablesOffset + slot * kTableStride;
    memset(table, 0, kCommandTableHeader + kPrdEntryBytes);
    H2dFis fis;
    bool to_device = false;
    uint32_t prds = 1;
    switch (request.m_op) {
    case Op::kRead:
        fis = h2d_fis(m_lba48 ? kAtaReadDmaExt : kAtaReadDma, request.m_lba, request.m_count,
                      m_lba48, true);
        break;
    case Op::kWrite:
        fis = h2d_fis(m_lba48 ? kAtaWriteDmaExt : kAtaWriteDma, request.m_lba, request.m_count,
                      m_lba48, true);
        to_device = true;
        break;
    case Op::kFlush:
        fis = h2d_fis(m_flush_ext ? kAtaFlushCacheExt : kAtaFlushCache, 0, 0, false, false);
        prds = 0;
        break;
    case Op::kCommand:
        fis = h2d_fis(kAtaIdentify, 0, 0, false, false);
        break;
    }
    memcpy(table, fis.m_bytes, kH2dFisBytes);
    if (prds != 0) {
        auto* const prd = reinterpret_cast<PrdEntry*>(table + kCommandTableHeader);
        *prd = PrdEntry{low(request.m_bus), high(request.m_bus), 0,
                        prd_count(request.m_bytes, true)};
    }
    auto* const header = reinterpret_cast<CommandHeader*>(control) + slot;
    *header = CommandHeader{header_flags(kH2dFisDwords, to_device, prds), 0, low(table_bus),
                            high(table_bus), {}};
    // The header and the table in memory before the HBA is told (an MMIO write).
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    write(kPxCi, 1u << slot);
    return true;
}

void Port::reap() {
    // Cleared whatever the port's state: a level-triggered INTx line stays up
    // while any PxIS bit is set, a recovery included.
    const uint32_t is = read(kPxIs);
    if (is != 0) {
        write(kPxIs, is);  // write-1-to-clear, before the HBA's bit
    }
    ack_hba();
    if (!m_live) {
        return;
    }
    const uint32_t ci = read(kPxCi);
    const size_t slots = m_controller->slots();
    // Commands whose PxCI bit cleared have finished. After a fatal error the
    // spec keeps the failing one set (PxCMD.CCS names it), but an HBA may clear
    // it as well (QEMU's does, before it raises TFES): then which one failed
    // is not known, so every command found finished in this pass fails with
    // it. An error may be reported for a command that worked, never success
    // for one that failed. Those still set fail in the recovery.
    const bool fatal = (is & kIsFatal) != 0;
    for (size_t slot = 0; slot < slots; ++slot) {
        if (m_requests.in_flight(slot) && (ci & (1u << slot)) == 0) {
            m_requests.complete(slot, fatal ? block::Status::kIoError : block::Status::kOk);
        }
    }
    if (fatal) {
        m_error = Error{is, read(kPxTfd), read(kPxSerr), cmd_current_slot(read(kPxCmd))};
        m_requests.request_recovery();
        return;
    }
    if ((is & kIsPhyChange) != 0 && ssts_detection(read(kPxSsts)) != kDetPresent) {
        m_link_lost = true;  // the device went: recovery finds no link, the disk goes offline
        m_requests.request_recovery();
    }
}

bool Port::recover(block::Status reason) {
    PciDevice& d = device();
    ++m_resets;
    m_live = false;
    if (m_error.m_is == 0) {
        // A timeout: no error was reported; the registers as they are now.
        m_error = Error{read(kPxIs), read(kPxTfd), read(kPxSerr), cmd_current_slot(read(kPxCmd))};
    }
    // 6.2.2.1: ST off and the list stopped; errors cleared; a COMRESET when the
    // device stays busy, after a timeout, or when the link changed.
    write(kPxCmd, read(kPxCmd) & ~kCmdStart);
    if (!wait_register(d, m_registers, kPxCmd, kCmdListRunning, 0, kStopTimeoutMs)) {
        return false;
    }
    write(kPxSerr, 0xFFFF'FFFFu);
    write(kPxIs, 0xFFFF'FFFFu);
    const bool busy = (read(kPxTfd) & (kTfdBusy | kTfdDrq)) != 0;
    const bool reset = reason == block::Status::kTimeout || busy || m_link_lost;
    lib::FixedString<160> line;
    line.format("port %u (%s): recovery after %s: PxIS 0x%08X, TFD 0x%04X (error 0x%02X), "
                "SERR 0x%08X%s",
                m_index, m_name, block::status_name(reason), m_error.m_is, m_error.m_tfd & 0xFFFF,
                tfd_error(m_error.m_tfd), m_error.m_serr,
                reset ? lib::StringView{"; COMRESET"} : "");
    d.log_line(line.view());
    if (reset) {
        if (!comreset()) {
            line.format("port %u (%s): no link after the COMRESET (DET %u): offline", m_index,
                        m_name, m_detection);
            d.log_line(line.view());
            return false;
        }
        write(kPxIs, 0xFFFF'FFFFu);
    }
    m_link_lost = false;
    m_error = Error{};
    write(kPxCmd, read(kPxCmd) | kCmdFisReceive | kCmdStart);
    m_live = true;
    return true;
}

// ---- The controller ----------------------------------------------------------------------

Port* Controller::port_for(uint32_t index) {
    for (Port& p : m_ports) {
        if (!p.used() && p.last_index() == index) {
            return &p;
        }
    }
    for (Port& p : m_ports) {
        if (!p.used() && p.last_index() == kNoPort) {
            return &p;
        }
    }
    for (Port& p : m_ports) {
        if (!p.used()) {
            return &p;
        }
    }
    return nullptr;
}

void Controller::handoff() {
    // 10.6.3: ask for ownership, wait for the BIOS to let go.
    write(kBohc, read(kBohc) | kBohcOsOwned);
    if (!wait_register(*m_device, m_abar, kBohc, kBohcBiosOwned, 0, kHandoffTimeoutMs) ||
        (read(kBohc) & kBohcBiosBusy) != 0) {
        static_cast<void>(
            wait_register(*m_device, m_abar, kBohc, kBohcBiosBusy, 0, kBiosBusyTimeoutMs));
    }
}

void Controller::describe(lib::FixedString<kMaxStatus>& text, lib::StringView tail) const {
    text.format("AHCI %u.%u %s", m_version >> 16, (m_version >> 8) & 0xFF,
                interrupt_kind_name(m_interrupt));
    if (m_interrupt != InterruptKind::kNone) {
        text.append_format(" 0x%02X", m_device->interrupt_vector());
    }
    text.append(":");
    size_t disks = 0;
    for (const Port& p : m_ports) {
        if (p.used() && p.live() && !p.name().empty()) {
            text.append_format(" %s=p%u", p.name(), p.index());
            ++disks;
        }
    }
    if (disks == 0) {
        text.append(" no disks");
    }
    if (m_other != 0) {
        text.append_format("; other 0x%X", m_other);
    }
    text.append(tail);
}

Status Controller::attach() {
    PciDevice& device = *m_device;
    lib::FixedString<160> line;

    BarMapping abar;
    if (device.map_bar(kAbarIndex, abar) != Status::kOk || abar.m_type != BarType::kMemory ||
        abar.m_size < kPortBase) {
        device.set_status("AHCI: no register window (BAR5)");
        return Status::kNoResources;
    }
    m_abar = abar.m_mmio;
    m_abar_bus = abar.m_bus_address;
    m_cap = read(kCap);
    m_version = read(kVs);
    // 10.1.2: AHCI mode, the handoff from the firmware, then a reset that
    // leaves every port idle whatever the firmware had running.
    if ((m_cap & kCapSam) == 0) {
        write(kGhc, read(kGhc) | kGhcAhciEnable);
    }
    m_cap2 = m_version >= 0x0001'0200 ? read(kCap2) : 0;
    if ((m_cap2 & kCap2BiosHandoff) != 0) {
        handoff();
    }
    write(kGhc, read(kGhc) | kGhcReset);
    if (!wait_register(device, m_abar, kGhc, kGhcReset, 0, kHbaResetTimeoutMs)) {
        device.set_status("AHCI: the HBA reset timed out");
        return Status::kTimeout;
    }
    if ((m_cap & kCapSam) == 0) {
        write(kGhc, read(kGhc) | kGhcAhciEnable);
    }
    m_cap = read(kCap);
    m_pi = read(kPi);
    m_slots = cap_slots(m_cap) < kSlots ? cap_slots(m_cap) : kSlots;

    if (device.request_interrupt(&on_interrupt, this, InterruptKind::kMsiX, m_interrupt) !=
        Status::kOk) {
        m_interrupt = InterruptKind::kNone;
    }
    device.set_bus_master(true);
    line.format("AHCI %u.%u at 0x%X: %u ports (implemented 0x%08X), ", m_version >> 16,
                (m_version >> 8) & 0xFF, m_abar_bus, cap_ports(m_cap), m_pi);
    line.append_format("%u command slots (%u used), %s-bit DMA%s; %s", cap_slots(m_cap), m_slots,
                       (m_cap & kCapS64a) != 0 ? lib::StringView{"64"} : lib::StringView{"32"},
                       (m_cap & kCapSncq) != 0 ? lib::StringView{", NCQ (not used)"} : "",
                       interrupt_kind_name(m_interrupt));
    if (m_interrupt != InterruptKind::kNone) {
        line.append_format(" vector 0x%02X", device.interrupt_vector());
    } else {
        line.append(" not available: completions are polled");
    }
    device.log_line(line.view());

    // Every implemented port: stopped, its memory, the link, the signature.
    for (uint32_t i = 0; i < kMaxPortIndex; ++i) {
        if ((m_pi & (1u << i)) == 0) {
            continue;
        }
        if (port_offset(i) + kPortStride > m_abar.size()) {
            line.format("port %u: its registers lie outside the ABAR; not used", i);
            device.log_line(line.view());
            continue;
        }
        Port* const port = port_for(i);
        if (port == nullptr) {
            line.format("port %u: more devices than the driver's %u ports; not used", i,
                        kMaxPorts);
            device.log_line(line.view());
            continue;
        }
        port->begin(*this, i, m_abar.subwindow(port_offset(i), kPortStride));
        switch (port->probe()) {
        case Found::kNothing:
            m_empty |= 1u << i;
            port->end();
            break;
        case Found::kNoLink:
            line.format("port %u: a device without a working link (DET %u); not used", i,
                        port->detection());
            device.log_line(line.view());
            port->end();
            break;
        case Found::kOther:
            m_other |= 1u << i;
            line.format("port %u: %s (signature 0x%08X): not supported, left alone", i,
                        signature_name(port->kind()), port->signature());
            device.log_line(line.view());
            port->end();
            break;
        case Found::kFailed:
            line.format("port %u: could not be stopped, or no DMA memory; not used", i);
            device.log_line(line.view());
            port->end();
            break;
        case Found::kAta:
            if (!port->start()) {
                line.format("port %u: no DMA memory for its bounce buffers; not used", i);
                device.log_line(line.view());
                port->shutdown();
            }
            break;
        }
    }
    write(kIs, 0xFFFF'FFFFu);
    if (m_interrupt != InterruptKind::kNone) {
        write(kGhc, read(kGhc) | kGhcInterruptEnable);
    }

    // The disks: identified (polled at boot), then registered.
    for (Port& port : m_ports) {
        if (!port.used() || !port.live()) {
            continue;
        }
        lib::FixedString<kMaxStatus> problem;
        if (port.identify(problem) != block::Status::kOk) {
            line.format("port %u: %s; not used", port.index(), problem.view());
            device.log_line(line.view());
            port.shutdown();
            continue;
        }
        lib::StringView name;
        if (device.add_disk(port.disk(), name) != Status::kOk) {
            line.format("port %u: the disk could not be registered", port.index());
            device.log_line(line.view());
            port.shutdown();
            continue;
        }
        port.set_name(name);
        const ata::Identity& id = port.identity();
        line.format("port %u: %s \"%s\", serial \"%s\", firmware \"%s\"", port.index(), name,
                    lib::StringView{id.m_model}, lib::StringView{id.m_serial},
                    lib::StringView{id.m_firmware});
        device.log_line(line.view());
        line.format("%s: %u sectors of %u bytes (%u MiB), %s DMA, write cache %s, FLUSH CACHE%s",
                    name, port.sectors(), port.sector_size(),
                    (port.sectors() << block::sector_shift(port.sector_size())) >> 20,
                    port.lba48() ? lib::StringView{"LBA48"} : lib::StringView{"LBA28"},
                    id.m_write_cache ? (id.m_write_cache_enabled ? "on" : "off") : "not reported",
                    id.m_flush_cache ? lib::StringView{""} : lib::StringView{" not supported"});
        device.log_line(line.view());
    }
    lib::FixedString<kMaxStatus> text;
    describe(text, "");
    device.set_status(text.view());
    return Status::kOk;
}

Status Controller::start() {
    // One sector from each disk, now that interrupts are on: did the
    // completion come by interrupt? start() runs under the device manager's
    // lock, one at a time, so one buffer serves every port.
    static constinit uint8_t sector[block::kMaxSectorSize] = {};
    size_t by_interrupt = 0;
    size_t polled = 0;
    size_t failed = 0;
    for (Port& port : m_ports) {
        if (!port.used() || !port.live() || port.name().empty()) {
            continue;
        }
        const QueueStats before = port.stats();
        if (port.read(0, 1, lib::Span<uint8_t>{sector, port.sector_size()}) !=
            block::Status::kOk) {
            ++failed;
            continue;
        }
        if (port.stats().m_by_interrupt > before.m_by_interrupt) {
            ++by_interrupt;
        } else {
            ++polled;
        }
    }
    lib::FixedString<kMaxStatus> text;
    describe(text, failed != 0                          ? lib::StringView{"; a read failed"}
                   : m_interrupt == InterruptKind::kNone ? lib::StringView{"; polled"}
                   : polled == 0                         ? lib::StringView{"; IRQ ok"}
                                                         : lib::StringView{"; IRQ lost"});
    m_device->set_status(text.view());
    return failed == 0 ? Status::kOk : Status::kDeviceError;
}

Status Controller::detach() {
    PciDevice& device = *m_device;
    if (device.remove_disks() != Status::kOk) {
        lib::FixedString<kMaxStatus> text;
        describe(text, "; in use");
        device.set_status(text.view());
        return Status::kBusy;
    }
    abandon();
    device.set_status("detached: disks unregistered, ports stopped, interrupt released");
    unbind();
    return Status::kOk;
}

void Controller::abandon() {
    if (!m_abar.valid()) {
        return;
    }
    write(kGhc, read(kGhc) & ~kGhcInterruptEnable);
    for (Port& port : m_ports) {
        if (port.used()) {
            port.shutdown();
        }
    }
    m_device->release_interrupt();
    m_device->set_bus_master(false);
}

void Controller::interrupt() {
    if (!m_abar.valid()) {
        return;
    }
    const uint32_t is = read(kIs);
    if (is == 0) {
        return;  // a shared INTx line: not this controller
    }
    for (Port& port : m_ports) {
        if (port.used() && (is & (1u << port.index())) != 0) {
            port.interrupt();
        }
    }
    // Ports without a disk of this driver: their status cleared too.
    for (uint32_t i = 0; i < kMaxPortIndex; ++i) {
        if ((is & (1u << i)) == 0 || port_offset(i) + kPortStride > m_abar.size()) {
            continue;
        }
        bool served = false;
        for (const Port& port : m_ports) {
            served = served || (port.used() && port.index() == i);
        }
        if (!served) {
            const size_t at = port_offset(i) + kPxIs;
            write(at, read(at));
        }
    }
    write(kIs, is);
}

// ---- The driver ------------------------------------------------------------------------

class AhciDriver final : public Driver {
public:
    constexpr AhciDriver()
        : Driver("ahci", "AHCI SATA controller: ATA disks by DMA", DeviceClass::kStorage,
                 lib::Span<const PciMatch>{kMatches}) {}

    Status attach(PciDevice& device) override {
        Controller* c = controller_for(device);
        if (c == nullptr) {
            return Status::kNoResources;
        }
        c->begin(device);
        const Status status = c->attach();
        if (status != Status::kOk) {
            c->abandon();
            c->unbind();  // the manager gives back the interrupt and the memory
        }
        return status;
    }

    [[nodiscard]] bool has_start() const override { return true; }

    Status start(PciDevice& device) override {
        Controller* c = bound(device);
        return c != nullptr ? c->start() : Status::kNotSupported;
    }

    [[nodiscard]] bool can_detach() const override { return true; }

    Status detach(PciDevice& device) override {
        Controller* c = bound(device);
        return c != nullptr ? c->detach() : Status::kNotSupported;
    }

private:
    [[nodiscard]] Controller* controller_for(const PciDevice& device) {
        for (Controller& c : m_controllers) {
            if (!c.bound() && c.last_device() == &device) {
                return &c;
            }
        }
        for (Controller& c : m_controllers) {
            if (!c.bound() && c.last_device() == nullptr) {
                return &c;
            }
        }
        for (Controller& c : m_controllers) {
            if (!c.bound()) {
                return &c;
            }
        }
        return nullptr;
    }

    [[nodiscard]] Controller* bound(const PciDevice& device) {
        for (Controller& c : m_controllers) {
            if (c.device() == &device) {
                return &c;
            }
        }
        return nullptr;
    }

    Controller m_controllers[kMaxControllers] = {};
};

constinit AhciDriver the_driver;

}  // namespace

Driver& driver() {
    return the_driver;
}

}  // namespace valk::drivers::ahci
