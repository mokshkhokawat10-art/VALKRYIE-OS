// The Intel 8254x Ethernet driver (ROADMAP 12.3, include/drivers/e1000.hpp).

#include "drivers/e1000.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/mmio.hpp"
#include "drivers/driver.hpp"
#include "drivers/net_device.hpp"
#include "lib/bytes.hpp"
#include "lib/fixed_string.hpp"
#include "lib/inet.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::drivers::e1000 {

namespace {

constexpr PciMatch kMatches[] = {
    {0x8086, 0x100E},  // 82540EM: QEMU's "e1000"
    {0x8086, 0x100F},  // 82545EM copper: QEMU's "e1000-82545em"
};

constexpr size_t kMaxInstances = 4;
constexpr uint32_t kResetTimeoutMs = 100;
constexpr uint32_t kEepromTimeoutMs = 20;
constexpr size_t kMaxStatus = 63;
constexpr size_t kRingBytes =
    kRxDescriptors * sizeof(RxDescriptor) + kTxDescriptors * sizeof(TxDescriptor);
static_assert(kRingBytes <= 4096, "both rings fit one page");

[[nodiscard]] constexpr uint32_t low(uint64_t v) {
    return static_cast<uint32_t>(v);
}
[[nodiscard]] constexpr uint32_t high(uint64_t v) {
    return static_cast<uint32_t>(v >> 32);
}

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

void on_interrupt(void* context);

class Nic final : public net::NetDevice {
public:
    constexpr Nic() = default;

    [[nodiscard]] bool bound() const { return m_device != nullptr; }
    [[nodiscard]] const PciDevice* last_device() const { return m_last_device; }
    [[nodiscard]] PciDevice* device() const { return m_device; }

    // Before attach(): every field fresh.
    void begin(PciDevice& device) {
        m_device = &device;
        m_last_device = &device;
        m_regs = arch::MmioWindow{};
        m_rings = DmaBuffer{};
        m_rx_buffers = DmaBuffer{};
        m_tx_buffers = DmaBuffer{};
        m_rx = nullptr;
        m_tx = nullptr;
        m_rx_next = 0;
        m_tx_next = 0;
        m_discarding = false;
        m_interrupt = InterruptKind::kNone;
        m_live = false;
        m_mac = net::MacAddress{};
        m_counters = net::Counters{};
        m_name = {};
        m_model = device.identity().m_device == 0x100F ? lib::StringView{"Intel 82545EM"}
                                                       : lib::StringView{"Intel 82540EM"};
    }

    [[nodiscard]] Status attach();
    [[nodiscard]] Status detach();
    // After a failed attach(): the device stopped before its memory goes back.
    void abandon();
    void unbind() { m_device = nullptr; }

    void interrupt() {
        if (!m_regs.valid()) {
            return;
        }
        const uint32_t cause = m_regs.read32(kIcr);  // reading clears it
        if (!m_live || (cause & kIntEnabled) == 0) {
            return;  // not this device's (a shared INTx line), or stopped
        }
        ++m_counters.m_interrupts;
        signal();
    }

    // ---- net::NetDevice ----
    [[nodiscard]] net::MacAddress mac() const override { return m_mac; }
    [[nodiscard]] bool link_up() const override {
        return m_live && (m_regs.read32(kStatus) & kStatusLinkUp) != 0;
    }
    [[nodiscard]] uint32_t speed_mbps() const override {
        return m_live ? status_speed_mbps(m_regs.read32(kStatus)) : 0;
    }
    [[nodiscard]] lib::StringView model() const override { return m_model; }
    [[nodiscard]] bool interrupt_driven() const override {
        return m_interrupt != InterruptKind::kNone;
    }
    [[nodiscard]] net::Status transmit(lib::Span<const uint8_t> frame) override;
    [[nodiscard]] bool receive(lib::Span<uint8_t> out, size_t& length) override;
    [[nodiscard]] net::Counters counters() const override {
        net::Counters c = m_counters;
        if (m_live) {
            m_counters.m_rx_missed += m_regs.read32(kMpc);  // cleared on read
            c.m_rx_missed = m_counters.m_rx_missed;
        }
        return c;
    }

private:
    [[nodiscard]] uint32_t read(size_t offset) const { return m_regs.read32(offset); }
    void write(size_t offset, uint32_t value) const { m_regs.write32(offset, value); }
    [[nodiscard]] bool wait(size_t offset, uint32_t mask, uint32_t value, uint32_t timeout_ms) {
        RegisterWait w{&m_regs, offset, mask, value};
        return m_device->wait_until(&register_matches, &w, timeout_ms);
    }
    void pause_ms(uint32_t ms) { static_cast<void>(m_device->wait_until(&never, nullptr, ms)); }
    [[nodiscard]] bool reset();
    [[nodiscard]] bool read_mac();
    void set_up_rings();
    void free_memory();
    void describe(lib::FixedString<kMaxStatus>& text) const;
    [[nodiscard]] Status fail(Status status, lib::StringView why) {
        m_device->set_status(why);
        return status;
    }

    PciDevice* m_device = nullptr;
    PciDevice* m_last_device = nullptr;
    arch::MmioWindow m_regs;
    DmaBuffer m_rings;
    DmaBuffer m_rx_buffers;
    DmaBuffer m_tx_buffers;
    volatile RxDescriptor* m_rx = nullptr;
    volatile TxDescriptor* m_tx = nullptr;
    uint32_t m_rx_next = 0;   // the next descriptor the device fills
    uint32_t m_tx_next = 0;   // the next descriptor the driver fills
    bool m_discarding = false;  // inside a frame split over descriptors
    InterruptKind m_interrupt = InterruptKind::kNone;
    bool m_live = false;
    net::MacAddress m_mac;
    mutable net::Counters m_counters;
    lib::StringView m_name;
    lib::StringView m_model;
};

void on_interrupt(void* context) {
    static_cast<Nic*>(context)->interrupt();
}

// 14.5: interrupts masked, a global reset (CTRL.RST clears itself), masked
// again; then the link up with auto speed detection, no link or PHY reset held.
bool Nic::reset() {
    write(kImc, 0xFFFF'FFFFu);
    write(kCtrl, read(kCtrl) | kCtrlReset);
    pause_ms(1);  // at least 1 us before the next access (14.5)
    if (!wait(kCtrl, kCtrlReset, 0, kResetTimeoutMs)) {
        return false;
    }
    write(kImc, 0xFFFF'FFFFu);
    static_cast<void>(read(kIcr));
    const uint32_t ctrl = read(kCtrl);
    write(kCtrl, (ctrl & ~(kCtrlLinkReset | kCtrlPhyReset)) | kCtrlSetLinkUp | kCtrlAutoSpeed);
    return true;
}

// The address the firmware or the EEPROM left in RAL0/RAH0, else the EEPROM's
// first three words (EERD); written back to RAL0/RAH0 with AV set.
bool Nic::read_mac() {
    const uint32_t ral = read(kRal0);
    const uint32_t rah = read(kRah0);
    if ((rah & kRahAddressValid) != 0 && (ral != 0 || (rah & 0xFFFF) != 0)) {
        for (size_t i = 0; i < 4; ++i) {
            m_mac.m_bytes[i] = static_cast<uint8_t>(ral >> (8 * i));
        }
        m_mac.m_bytes[4] = static_cast<uint8_t>(rah);
        m_mac.m_bytes[5] = static_cast<uint8_t>(rah >> 8);
    } else {
        for (uint32_t word = 0; word < 3; ++word) {
            write(kEerd, eerd_read(word));
            if (!wait(kEerd, kEerdDone, kEerdDone, kEepromTimeoutMs)) {
                return false;
            }
            const uint32_t data = read(kEerd) >> 16;
            m_mac.m_bytes[word * 2] = static_cast<uint8_t>(data);
            m_mac.m_bytes[word * 2 + 1] = static_cast<uint8_t>(data >> 8);
        }
    }
    bool zero = true;
    for (uint8_t b : m_mac.m_bytes) {
        zero = zero && b == 0;
    }
    if (zero || (m_mac.m_bytes[0] & 1) != 0) {
        return false;  // no address, or a multicast one
    }
    write(kRal0, uint32_t{m_mac.m_bytes[0]} | (uint32_t{m_mac.m_bytes[1]} << 8) |
                     (uint32_t{m_mac.m_bytes[2]} << 16) | (uint32_t{m_mac.m_bytes[3]} << 24));
    write(kRah0, uint32_t{m_mac.m_bytes[4]} | (uint32_t{m_mac.m_bytes[5]} << 8) | kRahAddressValid);
    return true;
}

// 14.4 and 14.5: receive and transmit rings, the multicast table cleared, no
// receive delay, the inter-packet gap for copper, then both units on.
void Nic::set_up_rings() {
    const uint64_t rx_ring = m_rings.m_bus_address;
    const uint64_t tx_ring = m_rings.m_bus_address + kRxDescriptors * sizeof(RxDescriptor);
    for (size_t i = 0; i < kRxDescriptors; ++i) {
        volatile RxDescriptor& d = m_rx[i];
        d.m_address = m_rx_buffers.m_bus_address + i * kBufferBytes;
        d.m_length = 0;
        d.m_checksum = 0;
        d.m_status = 0;
        d.m_errors = 0;
        d.m_special = 0;
    }
    for (size_t i = 0; i < kTxDescriptors; ++i) {
        volatile TxDescriptor& d = m_tx[i];
        d.m_address = m_tx_buffers.m_bus_address + i * kBufferBytes;
        d.m_length = 0;
        d.m_cso = 0;
        d.m_command = 0;
        d.m_status = kTxDone;  // free
        d.m_css = 0;
        d.m_special = 0;
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    for (size_t i = 0; i < 128; ++i) {
        write(kMta + 4 * i, 0);
    }
    write(kRdbal, low(rx_ring));
    write(kRdbah, high(rx_ring));
    write(kRdlen, static_cast<uint32_t>(kRxDescriptors * sizeof(RxDescriptor)));
    write(kRdh, 0);
    write(kRdt, static_cast<uint32_t>(kRxDescriptors - 1));  // all but one for the device
    write(kRdtr, 0);
    write(kTdbal, low(tx_ring));
    write(kTdbah, high(tx_ring));
    write(kTdlen, static_cast<uint32_t>(kTxDescriptors * sizeof(TxDescriptor)));
    write(kTdh, 0);
    write(kTdt, 0);
    write(kTipg, kTipgCopper);
    write(kTctl, tctl(0x0F, 0x40));  // collision threshold 15, distance 64 (full duplex)
    write(kRctl, kRctlEnable | kRctlBroadcast | kRctlStripCrc);
    m_rx_next = 0;
    m_tx_next = 0;
}

void Nic::describe(lib::FixedString<kMaxStatus>& text) const {
    text.format("%s %s, ", m_name, lib::format_mac(m_mac.m_bytes).view());
    if (link_up()) {
        text.append_format("link up %u Mb/s", speed_mbps());
    } else {
        text.append("no link");
    }
    text.append_format(", %s", interrupt_kind_name(m_interrupt));
    if (m_interrupt != InterruptKind::kNone) {
        text.append_format(" 0x%02X", m_device->interrupt_vector());
    }
}

Status Nic::attach() {
    PciDevice& device = *m_device;
    BarMapping bar;
    if (device.map_bar(0, bar) != Status::kOk || bar.m_type != BarType::kMemory ||
        bar.m_size < kRegisterWindow) {
        return fail(Status::kNoResources, "e1000: no register window (BAR0)");
    }
    m_regs = bar.m_mmio;
    if (!reset()) {
        return fail(Status::kTimeout, "e1000: the device reset timed out");
    }
    if (!read_mac()) {
        return fail(Status::kDeviceError, "e1000: no valid MAC address (RAL0 or EEPROM)");
    }
    if (device.allocate_dma(kRingBytes, m_rings) != Status::kOk ||
        device.allocate_dma(kRxDescriptors * kBufferBytes, m_rx_buffers) != Status::kOk ||
        device.allocate_dma(kTxDescriptors * kBufferBytes, m_tx_buffers) != Status::kOk) {
        free_memory();
        return fail(Status::kNoResources, "e1000: no DMA memory for its rings");
    }
    // Typed views of the DMA page: pointer casts, no integer becomes a pointer.
    m_rx = reinterpret_cast<volatile RxDescriptor*>(m_rings.m_bytes.data());
    m_tx = reinterpret_cast<volatile TxDescriptor*>(m_rings.m_bytes.data() +
                                                    kRxDescriptors * sizeof(RxDescriptor));
    if (device.request_interrupt(&on_interrupt, this, InterruptKind::kMsi, m_interrupt) !=
        Status::kOk) {
        m_interrupt = InterruptKind::kNone;
    }
    device.set_bus_master(true);
    set_up_rings();
    m_live = true;
    if (m_interrupt != InterruptKind::kNone) {
        write(kIms, kIntEnabled);
    }

    lib::FixedString<160> line;
    line.format("%s at 0x%X: MAC %s, %u receive and %u transmit descriptors of %u bytes; %s",
                m_model, bar.m_bus_address, lib::format_mac(m_mac.m_bytes).view(),
                kRxDescriptors, kTxDescriptors, kBufferBytes, interrupt_kind_name(m_interrupt));
    if (m_interrupt != InterruptKind::kNone) {
        line.append_format(" vector 0x%02X", device.interrupt_vector());
    } else {
        line.append(" not available: the stack polls the rings");
    }
    device.log_line(line.view());

    lib::StringView name;
    if (device.add_netif(*this, name) != Status::kOk) {
        abandon();
        return fail(Status::kNoResources, "e1000: the network stack has no free interface");
    }
    m_name = name;
    const uint32_t status = read(kStatus);
    line.format("%s: link %s", name,
                (status & kStatusLinkUp) != 0 ? lib::StringView{"up"} : lib::StringView{"down"});
    if ((status & kStatusLinkUp) != 0) {
        line.append_format(", %u Mb/s %s duplex", status_speed_mbps(status),
                           (status & kStatusFullDuplex) != 0 ? lib::StringView{"full"}
                                                             : lib::StringView{"half"});
    }
    device.log_line(line.view());
    lib::FixedString<kMaxStatus> text;
    describe(text);
    device.set_status(text.view());
    return Status::kOk;
}

void Nic::free_memory() {
    DmaBuffer* const buffers[] = {&m_tx_buffers, &m_rx_buffers, &m_rings};
    for (DmaBuffer* buffer : buffers) {
        if (!buffer->m_bytes.empty()) {
            m_device->free_dma(*buffer);
        }
    }
    m_rx = nullptr;
    m_tx = nullptr;
}

void Nic::abandon() {
    m_live = false;
    if (m_regs.valid()) {
        write(kImc, 0xFFFF'FFFFu);
        write(kRctl, 0);
        write(kTctl, 0);
        static_cast<void>(reset());
    }
    m_device->set_bus_master(false);
    free_memory();
}

Status Nic::detach() {
    PciDevice& device = *m_device;
    device.remove_netifs();  // the stack calls neither transmit() nor receive() any more
    abandon();
    device.release_interrupt();
    device.set_status("detached: interface removed, device reset, interrupt released");
    unbind();
    return Status::kOk;
}

net::Status Nic::transmit(lib::Span<const uint8_t> frame) {
    if (!m_live) {
        return net::Status::kStopped;
    }
    if (frame.size() < 14 || frame.size() > net::kMaxFrameBytes) {
        return net::Status::kBadLength;
    }
    // A descriptor is free once the device has set DD in it. The one after it
    // must be free too: a tail that caught up with the head would make the
    // whole ring look empty to the device (3.4).
    const uint32_t next = (m_tx_next + 1) % kTxDescriptors;
    if ((m_tx[m_tx_next].m_status & kTxDone) == 0 || (m_tx[next].m_status & kTxDone) == 0) {
        ++m_counters.m_tx_ring_full;
        return net::Status::kRingFull;
    }
    volatile TxDescriptor& d = m_tx[m_tx_next];
    memcpy(m_tx_buffers.m_bytes.data() + size_t{m_tx_next} * kBufferBytes, frame.data(),
           frame.size());
    d.m_length = static_cast<uint16_t>(frame.size());
    d.m_cso = 0;
    d.m_css = 0;
    d.m_special = 0;
    d.m_command = kTxEndOfPacket | kTxInsertCrc | kTxReportStatus;
    d.m_status = 0;
    // The descriptor and the buffer in memory before the device is told (MMIO).
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    m_tx_next = next;
    write(kTdt, m_tx_next);
    ++m_counters.m_tx_frames;
    m_counters.m_tx_bytes += frame.size();
    return net::Status::kOk;
}

bool Nic::receive(lib::Span<uint8_t> out, size_t& length) {
    if (!m_live) {
        return false;
    }
    for (size_t polled = 0; polled < kRxDescriptors; ++polled) {
        volatile RxDescriptor& d = m_rx[m_rx_next];
        const uint8_t status = d.m_status;
        if ((status & kRxDone) == 0) {
            return false;
        }
        __atomic_thread_fence(__ATOMIC_ACQUIRE);  // the length and data after DD
        const size_t size = d.m_length;
        const uint8_t errors = d.m_errors;
        const bool end = (status & kRxEndOfPacket) != 0;
        // A frame split over descriptors (longer than a buffer: never with LPE
        // off) is dropped whole, up to its last descriptor.
        const bool good = !m_discarding && end && (errors & kRxFrameErrors) == 0 &&
                          size >= 14 && size <= out.size() && size <= kBufferBytes;
        if (good) {
            memcpy(out.data(), m_rx_buffers.m_bytes.data() + size_t{m_rx_next} * kBufferBytes,
                   size);
        } else {
            ++m_counters.m_rx_errors;
        }
        m_discarding = !end;
        d.m_status = 0;
        d.m_errors = 0;
        d.m_length = 0;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        const uint32_t given = m_rx_next;
        m_rx_next = (m_rx_next + 1) % kRxDescriptors;
        write(kRdt, given);  // back to the device
        if (good) {
            length = size;
            ++m_counters.m_rx_frames;
            m_counters.m_rx_bytes += size;
            return true;
        }
    }
    return false;
}

class E1000Driver final : public Driver {
public:
    constexpr E1000Driver()
        : Driver("e1000", "Intel 8254x Gigabit Ethernet (82540EM, 82545EM)",
                 DeviceClass::kNetwork, lib::Span<const PciMatch>{kMatches}) {}

    Status attach(PciDevice& device) override {
        Nic* nic = instance_for(device);
        if (nic == nullptr) {
            return Status::kNoResources;
        }
        nic->begin(device);
        const Status status = nic->attach();
        if (status != Status::kOk) {
            nic->unbind();  // the manager gives back the interrupt and the memory
        }
        return status;
    }

    [[nodiscard]] bool can_detach() const override { return true; }

    Status detach(PciDevice& device) override {
        Nic* nic = bound(device);
        return nic != nullptr ? nic->detach() : Status::kNotSupported;
    }

private:
    // The instance that served `device` before (so that its interface keeps its
    // object and name), else one never used, else any free one.
    [[nodiscard]] Nic* instance_for(const PciDevice& device) {
        for (Nic& n : m_instances) {
            if (!n.bound() && n.last_device() == &device) {
                return &n;
            }
        }
        for (Nic& n : m_instances) {
            if (!n.bound() && n.last_device() == nullptr) {
                return &n;
            }
        }
        for (Nic& n : m_instances) {
            if (!n.bound()) {
                return &n;
            }
        }
        return nullptr;
    }

    [[nodiscard]] Nic* bound(const PciDevice& device) {
        for (Nic& n : m_instances) {
            if (n.device() == &device) {
                return &n;
            }
        }
        return nullptr;
    }

    Nic m_instances[kMaxInstances] = {};
};

constinit E1000Driver the_driver;

}  // namespace

Driver& driver() {
    return the_driver;
}

}  // namespace valk::drivers::e1000
