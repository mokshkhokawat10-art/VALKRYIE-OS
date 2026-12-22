// The VirtIO PCI transport, modern interface (ROADMAP 11.2-11.3,
// include/drivers/virtio/pci_transport.hpp).

#include "drivers/virtio/pci_transport.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/mmio.hpp"
#include "drivers/driver.hpp"
#include "drivers/virtio/virtio.hpp"
#include "lib/string_view.hpp"

namespace valk::drivers::virtio {

namespace {

constexpr size_t kTypeSlots = 5;  // cfg_type 1-4 are used; index 0 unused

[[nodiscard]] bool status_is_zero(void* context) {
    return static_cast<const arch::MmioWindow*>(context)->read8(kCommonDeviceStatus) == 0;
}

}  // namespace

lib::StringView transport_status_name(TransportStatus status) {
    switch (status) {
    case TransportStatus::kOk:
        return "ok";
    case TransportStatus::kLegacyOnly:
        return "legacy-only device (no VIRTIO 1.0)";
    case TransportStatus::kMissing:
        return "a virtio structure is missing";
    case TransportStatus::kBadCapability:
        return "malformed virtio capability";
    case TransportStatus::kIoSpace:
        return "virtio structure in I/O space";
    case TransportStatus::kNoResources:
        return "BAR not mappable";
    case TransportStatus::kResetTimeout:
        return "device reset timed out";
    case TransportStatus::kFeaturesMissing:
        return "required feature not offered";
    case TransportStatus::kFeaturesRefused:
        return "device refused the features";
    case TransportStatus::kNoQueue:
        return "no usable virtqueue";
    case TransportStatus::kVectorRefused:
        return "MSI-X vector refused";
    }
    return "unknown";
}

TransportStatus PciTransport::map(const Region& region, size_t min_length, arch::MmioWindow& out,
                                  uint64_t* bus) {
    BarMapping bar;
    if (m_device->map_bar(region.m_bar, bar) != Status::kOk) {
        return TransportStatus::kNoResources;
    }
    if (bar.m_type != BarType::kMemory) {
        return TransportStatus::kIoSpace;
    }
    if (region.m_length < min_length) {
        return TransportStatus::kBadCapability;
    }
    out = bar.m_mmio.subwindow(region.m_offset, region.m_length);
    if (!out.valid()) {
        return TransportStatus::kBadCapability;
    }
    if (bus != nullptr) {
        *bus = bar.m_bus_address + region.m_offset;
    }
    return TransportStatus::kOk;
}

TransportStatus PciTransport::init(PciDevice& device) {
    *this = PciTransport{};
    // The first capability of each type the driver uses (4.1.4: "the driver
    // SHOULD use the first instance"); a reserved BAR number makes the
    // capability one to ignore.
    Region regions[kTypeSlots] = {};
    uint32_t multiplier = 0;
    for (const PciCapability& cap : device.capabilities()) {
        if (cap.m_id != kCapabilityVendorSpecific) {
            continue;
        }
        const auto at = static_cast<uint16_t>(cap.m_offset);
        const uint8_t type = device.read8(static_cast<uint16_t>(at + kCapType));
        if (type < static_cast<uint8_t>(CapType::kCommon) ||
            type > static_cast<uint8_t>(CapType::kDevice) || regions[type].m_found) {
            continue;
        }
        const uint8_t bar = device.read8(static_cast<uint16_t>(at + kCapBar));
        if (bar > 5) {
            continue;
        }
        const uint8_t length = device.read8(static_cast<uint16_t>(at + kCapLength));
        const bool notify = type == static_cast<uint8_t>(CapType::kNotify);
        if (length < (notify ? kNotifyCapMinLength : kCapMinLength)) {
            return TransportStatus::kBadCapability;
        }
        regions[type] = Region{bar, device.read32(static_cast<uint16_t>(at + kCapOffset)),
                               device.read32(static_cast<uint16_t>(at + kCapRegionLength)), true};
        if (notify) {
            multiplier = device.read32(static_cast<uint16_t>(at + kCapNotifyMultiplier));
        }
    }
    const Region& common = regions[static_cast<uint8_t>(CapType::kCommon)];
    const Region& notify = regions[static_cast<uint8_t>(CapType::kNotify)];
    const Region& isr = regions[static_cast<uint8_t>(CapType::kIsr)];
    const Region& config = regions[static_cast<uint8_t>(CapType::kDevice)];
    if (!common.m_found) {
        return TransportStatus::kLegacyOnly;
    }
    if (!notify.m_found || !isr.m_found) {
        return TransportStatus::kMissing;
    }
    m_device = &device;
    TransportStatus status = map(common, kCommonSize, m_common, &m_layout.m_common_bus);
    if (status == TransportStatus::kOk) {
        status = map(notify, 2, m_notify, nullptr);
    }
    if (status == TransportStatus::kOk) {
        status = map(isr, 1, m_isr, nullptr);
    }
    if (status == TransportStatus::kOk && config.m_found) {
        status = map(config, 1, m_device_config, nullptr);
    }
    if (status != TransportStatus::kOk) {
        *this = PciTransport{};
        return status;
    }
    m_notify_multiplier = multiplier;
    m_layout.m_common_bar = common.m_bar;
    m_layout.m_notify_bar = notify.m_bar;
    m_layout.m_isr_bar = isr.m_bar;
    m_layout.m_device_bar = config.m_bar;
    m_layout.m_notify_multiplier = multiplier;
    return TransportStatus::kOk;
}

TransportStatus PciTransport::reset(uint32_t timeout_ms) {
    m_common.write8(kCommonDeviceStatus, 0);
    if (!m_device->wait_until(&status_is_zero, &m_common, timeout_ms)) {
        return TransportStatus::kResetTimeout;
    }
    return TransportStatus::kOk;
}

uint8_t PciTransport::status() const {
    return m_common.read8(kCommonDeviceStatus);
}

void PciTransport::add_status(uint8_t bits) {
    m_common.write8(kCommonDeviceStatus, static_cast<uint8_t>(status() | bits));
}

TransportStatus PciTransport::negotiate(Features wanted, Features required, Features& offered,
                                        Features& accepted) {
    add_status(kStatusAcknowledge);
    add_status(kStatusDriver);
    m_common.write32(kCommonDeviceFeatureSelect, 0);
    const uint32_t low = m_common.read32(kCommonDeviceFeature);
    m_common.write32(kCommonDeviceFeatureSelect, 1);
    const uint32_t high = m_common.read32(kCommonDeviceFeature);
    offered = Features{high} << 32 | low;
    const Negotiation result = virtio::negotiate(offered, wanted, required);
    if (!result.ok()) {
        add_status(kStatusFailed);
        return TransportStatus::kFeaturesMissing;
    }
    m_common.write32(kCommonDriverFeatureSelect, 0);
    m_common.write32(kCommonDriverFeature, static_cast<uint32_t>(result.m_accepted));
    m_common.write32(kCommonDriverFeatureSelect, 1);
    m_common.write32(kCommonDriverFeature, static_cast<uint32_t>(result.m_accepted >> 32));
    add_status(kStatusFeaturesOk);
    // 3.1.1: the device clears FEATURES_OK if it cannot work with the subset.
    if ((status() & kStatusFeaturesOk) == 0) {
        add_status(kStatusFailed);
        return TransportStatus::kFeaturesRefused;
    }
    accepted = result.m_accepted;
    return TransportStatus::kOk;
}

uint16_t PciTransport::queue_count() const {
    return m_common.read16(kCommonNumQueues);
}

void PciTransport::select(uint16_t queue) {
    m_common.write16(kCommonQueueSelect, queue);
}

uint16_t PciTransport::queue_max_size() const {
    return m_common.read16(kCommonQueueSize);
}

void PciTransport::set_queue_size(uint16_t size) {
    m_common.write16(kCommonQueueSize, size);
}

void PciTransport::set_queue_rings(uint64_t desc, uint64_t driver, uint64_t device) {
    // As two 32-bit halves each, low first (4.1.3.1 allows it).
    m_common.write32(kCommonQueueDesc, static_cast<uint32_t>(desc));
    m_common.write32(kCommonQueueDesc + 4, static_cast<uint32_t>(desc >> 32));
    m_common.write32(kCommonQueueDriver, static_cast<uint32_t>(driver));
    m_common.write32(kCommonQueueDriver + 4, static_cast<uint32_t>(driver >> 32));
    m_common.write32(kCommonQueueDevice, static_cast<uint32_t>(device));
    m_common.write32(kCommonQueueDevice + 4, static_cast<uint32_t>(device >> 32));
}

bool PciTransport::set_queue_vector(uint16_t vector) {
    m_common.write16(kCommonQueueMsixVector, vector);
    return m_common.read16(kCommonQueueMsixVector) == vector;
}

bool PciTransport::set_config_vector(uint16_t vector) {
    m_common.write16(kCommonConfigMsixVector, vector);
    return m_common.read16(kCommonConfigMsixVector) == vector;
}

void PciTransport::enable_queue() {
    m_common.write16(kCommonQueueEnable, 1);
}

bool PciTransport::bind_notify(uint16_t queue) {
    if (queue >= kMaxQueues) {
        return false;
    }
    const uint64_t offset = uint64_t{m_common.read16(kCommonQueueNotifyOff)} * m_notify_multiplier;
    if (offset > m_notify.size() || m_notify.size() - offset < 2) {
        return false;
    }
    m_notify_offset[queue] = static_cast<size_t>(offset);
    return true;
}

void PciTransport::notify(uint16_t queue) const {
    m_notify.write16(m_notify_offset[queue], queue);
}

uint8_t PciTransport::read_isr() const {
    return m_isr.read8(0);
}

uint8_t PciTransport::config_generation() const {
    return m_common.read8(kCommonConfigGeneration);
}

uint32_t PciTransport::read_config32(size_t offset) const {
    return m_device_config.read32(offset);
}

uint64_t PciTransport::read_config64(size_t offset) const {
    uint64_t value = 0;
    // 4.1.4.3.1: read until the generation stays the same; a device that keeps
    // changing it gets the last reading.
    for (int attempt = 0; attempt < 16; ++attempt) {
        const uint8_t before = config_generation();
        const uint32_t low = m_device_config.read32(offset);
        const uint32_t high = m_device_config.read32(offset + 4);
        value = uint64_t{high} << 32 | low;
        if (config_generation() == before) {
            break;
        }
    }
    return value;
}

}  // namespace valk::drivers::virtio
