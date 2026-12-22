#pragma once

// The network device interface (ROADMAP 12.1, ARCHITECTURE.md §7): what a NIC
// driver implements for the network stack (include/net/net.hpp), as a block
// driver implements drivers/block_device.hpp for the storage registry.
//
// - A device moves whole Ethernet frames (destination, source, type, payload;
//   no CRC, which the hardware adds and checks): transmit() copies a frame into
//   the device's own DMA memory and hands it over, receive() copies the next
//   received frame out of it. The stack never gives the device a buffer of its
//   own, so a device that writes late cannot corrupt the stack's memory.
// - The stack calls transmit() and receive() from thread context with its lock
//   held (interrupts off: kernel/net/), never from an interrupt handler, so a
//   driver needs no lock of its own for its rings.
// - The driver's interrupt handler only clears the device's interrupt cause and
//   calls signal(), which runs the stack's event handler: it wakes the network
//   thread, which then calls receive() until it returns false.
// - A driver registers each device with PciDevice::add_netif() (drivers/driver.hpp);
//   the stack names it eth0, eth1, ...

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::drivers::net {

inline constexpr size_t kMacBytes = 6;
inline constexpr size_t kMaxFrameBytes = 1514;  // 14-byte header and a 1500-byte MTU
inline constexpr size_t kMinFrameBytes = 60;

struct MacAddress {
    uint8_t m_bytes[kMacBytes] = {};
};

enum class Status : uint8_t {
    kOk,
    kRingFull,   // every transmit descriptor is still the device's: try later
    kLinkDown,
    kBadLength,  // shorter than a header or longer than kMaxFrameBytes
    kStopped,    // the device was stopped (detached)
};

[[nodiscard]] constexpr lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kRingFull:
        return "transmit ring full";
    case Status::kLinkDown:
        return "link down";
    case Status::kBadLength:
        return "bad frame length";
    case Status::kStopped:
        return "device stopped";
    }
    return "unknown";
}

// The device's own counters.
struct Counters {
    uint64_t m_rx_frames = 0;
    uint64_t m_rx_bytes = 0;
    uint64_t m_rx_errors = 0;   // frames the device marked bad, or too long
    uint64_t m_rx_missed = 0;   // frames the device dropped: no free descriptor
    uint64_t m_tx_frames = 0;
    uint64_t m_tx_bytes = 0;
    uint64_t m_tx_ring_full = 0;
    uint64_t m_interrupts = 0;
};

// Called in interrupt context; must not block.
using EventHandler = void (*)(void* context);

class NetDevice {
public:
    NetDevice(const NetDevice&) = delete;
    NetDevice& operator=(const NetDevice&) = delete;

    [[nodiscard]] virtual MacAddress mac() const = 0;
    [[nodiscard]] virtual bool link_up() const = 0;
    [[nodiscard]] virtual uint32_t speed_mbps() const = 0;  // 0: unknown
    [[nodiscard]] virtual lib::StringView model() const = 0;
    // Whether the device raises interrupts; if not, the stack polls it.
    [[nodiscard]] virtual bool interrupt_driven() const = 0;
    [[nodiscard]] virtual Status transmit(lib::Span<const uint8_t> frame) = 0;
    // The next received frame into `out` (kMaxFrameBytes at least): true with
    // its length, false when none is waiting.
    [[nodiscard]] virtual bool receive(lib::Span<uint8_t> out, size_t& length) = 0;
    [[nodiscard]] virtual Counters counters() const = 0;

    // The stack's handler for "frames arrived, or the link changed".
    void set_event_handler(EventHandler handler, void* context) {
        const arch::InterruptGuard guard;
        m_handler = handler;
        m_context = context;
    }

protected:
    constexpr NetDevice() = default;
    ~NetDevice() = default;

    // From the driver's interrupt handler.
    void signal() const {
        if (m_handler != nullptr) {
            m_handler(m_context);
        }
    }

private:
    EventHandler m_handler = nullptr;
    void* m_context = nullptr;
};

}  // namespace valk::drivers::net
