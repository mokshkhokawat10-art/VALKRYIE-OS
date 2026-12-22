#pragma once

// The VirtIO PCI transport, modern interface (ROADMAP 11.2-11.3, VIRTIO 1.2
// section 4.1; constants in virtio/virtio.hpp). A device driver
// (drivers/virtio_blk.hpp) owns one per device and reaches the device only
// through it:
//
//   init(device)        finds the vendor-specific capabilities (the first of
//                       each type, as 4.1.4 says) and maps their BAR windows
//                       through the PciDevice (MMIO above 4 GiB too, 11.1)
//   reset(), status     the device status handshake (3.1.1)
//   negotiate(...)      feature negotiation: device features, the driver's
//                       choice, FEATURES_OK and its check (11.3)
//   queue setup         size, ring addresses, MSI-X vector, enable (4.1.5.1.3)
//   notify(queue)       the queue's notification address
//   read_isr()          the ISR status byte, for INTx
//   config reads        the device-specific structure, consistent across
//                       config_generation (4.1.4.3.1)
//
// Every access goes through an MmioWindow of the structure's own length, so a
// field outside it panics instead of touching another register. Structures in
// I/O space (allowed by 4.1.4) are not supported: init() says so.

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/mmio.hpp"
#include "drivers/driver.hpp"
#include "drivers/virtio/virtio.hpp"
#include "lib/string_view.hpp"

namespace valk::drivers::virtio {

enum class TransportStatus : uint8_t {
    kOk,
    kLegacyOnly,       // no common configuration capability: a 0.9.5 device
    kMissing,          // a required structure (notify, ISR, device) is absent
    kBadCapability,    // a capability too short, a BAR out of range, a region outside its BAR
    kIoSpace,          // a structure in an I/O BAR: not supported
    kNoResources,      // its BAR could not be mapped
    kResetTimeout,     // the device status did not read 0 after the reset
    kFeaturesMissing,  // the device does not offer a required feature
    kFeaturesRefused,  // FEATURES_OK did not stay set
    kNoQueue,          // the queue does not exist (size 0), or is too small
    kVectorRefused,    // the device did not take an MSI-X vector
};

[[nodiscard]] lib::StringView transport_status_name(TransportStatus status);

class PciTransport {
public:
    constexpr PciTransport() = default;

    [[nodiscard]] TransportStatus init(PciDevice& device);
    [[nodiscard]] bool ready() const { return m_device != nullptr; }

    // Device status (2.1). reset() writes 0 and waits (at most `timeout_ms`)
    // until it reads back 0: only then has the device let go of the queues.
    [[nodiscard]] TransportStatus reset(uint32_t timeout_ms);
    [[nodiscard]] uint8_t status() const;
    void add_status(uint8_t bits);

    // ACKNOWLEDGE and DRIVER, then the features: what the device offers of
    // `wanted` and `required` is written back, FEATURES_OK set and read back.
    // `offered` and `accepted` get the two sets. On a failure the device is
    // marked FAILED.
    [[nodiscard]] TransportStatus negotiate(Features wanted, Features required, Features& offered,
                                            Features& accepted);

    // Queues. select() first; then the others apply to the selected one.
    [[nodiscard]] uint16_t queue_count() const;
    void select(uint16_t queue);
    [[nodiscard]] uint16_t queue_max_size() const;
    void set_queue_size(uint16_t size);
    void set_queue_rings(uint64_t desc, uint64_t driver, uint64_t device);
    // The selected queue's MSI-X vector, or kNoVector; false if the device
    // reads back another value (it could not allocate the vector).
    [[nodiscard]] bool set_queue_vector(uint16_t vector);
    [[nodiscard]] bool set_config_vector(uint16_t vector);
    void enable_queue();
    // Where the selected queue's notifications go. false if that lies
    // outside the notify structure.
    [[nodiscard]] bool bind_notify(uint16_t queue);
    // A notification for `queue` (bind_notify() ran for it).
    void notify(uint16_t queue) const;

    // The ISR status byte; reading clears it and lowers INTx.
    [[nodiscard]] uint8_t read_isr() const;

    // The device-specific structure.
    [[nodiscard]] size_t device_config_size() const { return m_device_config.size(); }
    [[nodiscard]] uint8_t config_generation() const;
    [[nodiscard]] uint32_t read_config32(size_t offset) const;
    // A 64-bit field, read as two halves until config_generation stays the same.
    [[nodiscard]] uint64_t read_config64(size_t offset) const;

    // For the log: where the structures are.
    struct Layout {
        uint8_t m_common_bar = 0;
        uint8_t m_notify_bar = 0;
        uint8_t m_isr_bar = 0;
        uint8_t m_device_bar = 0;
        uint32_t m_notify_multiplier = 0;
        uint64_t m_common_bus = 0;  // the common structure's bus address
    };
    [[nodiscard]] const Layout& layout() const { return m_layout; }

private:
    struct Region {
        uint8_t m_bar = 0;
        uint32_t m_offset = 0;
        uint32_t m_length = 0;
        bool m_found = false;
    };

    [[nodiscard]] TransportStatus map(const Region& region, size_t min_length,
                                      arch::MmioWindow& out, uint64_t* bus);

    PciDevice* m_device = nullptr;
    arch::MmioWindow m_common;
    arch::MmioWindow m_notify;
    arch::MmioWindow m_isr;
    arch::MmioWindow m_device_config;
    uint32_t m_notify_multiplier = 0;
    static constexpr size_t kMaxQueues = 4;
    size_t m_notify_offset[kMaxQueues] = {};
    Layout m_layout;
};

}  // namespace valk::drivers::virtio
