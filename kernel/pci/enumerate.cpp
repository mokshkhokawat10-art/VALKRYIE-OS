// PCI enumeration and the table of functions (ROADMAP 10.2, 10.3,
// ARCHITECTURE.md §7). One pass at boot, with interrupts off: the buses are
// visited breadth-first from the root buses through a bounded queue (no
// recursion), each function's header is read into the table and logged.

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "core/log.hpp"
#include "lib/fixed_string.hpp"
#include "lib/string_view.hpp"
#include "pci/config.hpp"
#include "pci/ids.hpp"
#include "pci/pci.hpp"
#include "pci_internal.hpp"

namespace valk::pci {

namespace {

constinit Function functions[kMaxFunctions] = {};
constinit size_t count = 0;
constinit Stats the_stats = {};
constinit bool done = false;

// The buses still to scan, each with the table index of the bridge in front of
// it. A bus is queued at most once (`queued`), so 256 entries always suffice.
struct BusQueue {
    uint8_t m_bus[kBusCount] = {};
    uint8_t m_parent[kBusCount] = {};
    uint16_t m_head = 0;
    uint16_t m_tail = 0;
    uint32_t m_queued[kBusCount / 32] = {};

    [[nodiscard]] bool empty() const { return m_head == m_tail; }

    // False if the bus was queued before.
    bool push(uint8_t bus, uint8_t parent) {
        uint32_t& word = m_queued[bus >> 5];
        const uint32_t bit = 1u << (bus & 31);
        if ((word & bit) != 0) {
            return false;
        }
        word |= bit;
        m_bus[m_tail] = bus;
        m_parent[m_tail] = parent;
        ++m_tail;
        return true;
    }

    void pop(uint8_t& bus, uint8_t& parent) {
        bus = m_bus[m_head];
        parent = m_parent[m_head];
        ++m_head;
    }
};

// Too large for the boot stack's 512-byte object limit (CLAUDE.md); used once.
constinit BusQueue queue = {};

[[nodiscard]] bool present(Address address) {
    return read16(address, kVendorId) != kNoVendor;
}

void read_capabilities(Function& f) {
    if ((f.m_status & kStatusCapabilities) == 0) {
        return;
    }
    uint8_t at = read8(f.m_address, kCapabilitiesPointer) & 0xFC;
    // Bounded: a looping or corrupt list ends after kMaxCapabilityWalk entries.
    for (size_t step = 0; step < kMaxCapabilityWalk && at >= kCapabilityFirstOffset; ++step) {
        const uint8_t id = read8(f.m_address, at);
        const uint8_t next = read8(f.m_address, static_cast<uint16_t>(at + 1)) & 0xFC;
        if (f.m_capability_count < kMaxCapabilities) {
            f.m_capabilities[f.m_capability_count++] = Capability{id, at};
        } else {
            f.m_capabilities_truncated = true;
        }
        uint8_t* slot = nullptr;
        switch (static_cast<CapabilityId>(id)) {
        case CapabilityId::kMsi:
            slot = &f.m_msi;
            break;
        case CapabilityId::kMsiX:
            slot = &f.m_msix;
            break;
        case CapabilityId::kPciExpress:
            slot = &f.m_pcie;
            break;
        case CapabilityId::kPowerManagement:
            slot = &f.m_power_management;
            break;
        default:
            break;
        }
        if (slot != nullptr && *slot == 0) {
            *slot = at;
        }
        at = next;
    }
}

// Sizes every BAR: all ones written, the mask read back, the value restored.
// The function's I/O and memory decoding is off meanwhile, so that no access
// meant for another device lands on a BAR that briefly covers it. Host bridges
// keep theirs: on some chipsets that would cut off main memory.
void read_bars(Function& f) {
    const bool host_bridge = f.m_class == kClassBridge && f.m_subclass == kSubclassHostBridge;
    const arch::InterruptGuard guard;
    if (!host_bridge) {
        write16(f.m_address, kCommand,
                static_cast<uint16_t>(f.m_command & ~(kCommandIoSpace | kCommandMemorySpace)));
    }
    for (uint8_t i = 0; i < f.m_bar_count; ++i) {
        const auto reg = static_cast<uint16_t>(kBar0 + 4 * i);
        const uint32_t low = read32(f.m_address, reg);
        write32(f.m_address, reg, 0xFFFF'FFFFu);
        const uint32_t low_mask = read32(f.m_address, reg);
        write32(f.m_address, reg, low);

        BarKind kind = bar_kind(low);
        uint32_t high = 0;
        uint32_t high_mask = 0;
        const bool upper_half = kind == BarKind::kMemory64 && i + 1 < f.m_bar_count;
        if (upper_half) {
            const auto next = static_cast<uint16_t>(reg + 4);
            high = read32(f.m_address, next);
            write32(f.m_address, next, 0xFFFF'FFFFu);
            high_mask = read32(f.m_address, next);
            write32(f.m_address, next, high);
        } else if (kind == BarKind::kMemory64) {
            kind = BarKind::kMemory32;  // a 64-bit BAR in the last slot: only its low half exists
        }
        const uint64_t size = bar_size(low_mask, high_mask, kind);
        if (size != 0) {
            f.m_bars[i] = Bar{kind, kind != BarKind::kIo && (low & kBarPrefetchable) != 0,
                              bar_base(low, high), size};
        }
        if (upper_half) {
            ++i;
        }
    }
    if (!host_bridge) {
        write16(f.m_address, kCommand, f.m_command);
    }
}

void log_function(const Function& f) {
    const lib::StringView model = device_name(f.m_vendor, f.m_device);
    const lib::StringView vendor = vendor_name(f.m_vendor);
    const lib::StringView interface = prog_if_name(f.m_class, f.m_subclass, f.m_prog_if);
    lib::FixedString<96> line;
    line.append(class_name(f.m_class, f.m_subclass));
    if (!interface.empty()) {
        line.append_format(" (%s)", interface);
    }
    line.append(": ");
    line.append(vendor.empty() ? lib::StringView{"unknown vendor"} : vendor);
    line.append(" ");
    line.append(model.empty() ? lib::StringView{"device"} : model);
    log::info("pci: %02X:%02X.%u [%04X:%04X] %s (rev %02X)", f.m_address.m_bus,
              f.m_address.m_device, f.m_address.m_function, f.m_vendor, f.m_device, line.view(),
              f.m_revision);

    for (uint8_t i = 0; i < f.m_bar_count; ++i) {
        const Bar& bar = f.m_bars[i];
        if (bar.m_kind == BarKind::kNone) {
            continue;
        }
        line.clear();
        line.format("BAR%u %s 0x%X, ", i,
                    bar.m_kind == BarKind::kIo         ? lib::StringView{"I/O"}
                    : bar.m_kind == BarKind::kMemory64 ? lib::StringView{"mem64"}
                                                       : lib::StringView{"mem32"},
                    bar.m_base);
        append_size(line, bar.m_size);
        if (bar.m_prefetchable) {
            line.append(", prefetchable");
        }
        if (bar.m_base == 0) {
            line.append(", unassigned");
        }
        log::info("pci:   %s", line.view());
    }
    line.clear();
    if (f.m_interrupt_pin != kInterruptPinNone) {
        if (f.m_interrupt_line < 16) {
            line.format("INT%c, IRQ %u", pin_letter(f.m_interrupt_pin), f.m_interrupt_line);
        } else {
            line.format("INT%c, IRQ not routed", pin_letter(f.m_interrupt_pin));
        }
    } else {
        line.append("no INTx pin");
    }
    if (f.m_capability_count > 0) {
        line.append("; capabilities:");
        for (uint8_t i = 0; i < f.m_capability_count; ++i) {
            line.append(" ");
            line.append(capability_name(f.m_capabilities[i].m_id));
        }
        if (f.m_capabilities_truncated) {
            line.append(" ...");
        }
    }
    log::info("pci:   %s", line.view());
    if (f.is_bridge()) {
        if (f.m_secondary_bus == 0) {
            log::warn("pci:   bridge without bus numbers from the firmware: its buses are not "
                      "scanned");
        } else {
            log::info("pci:   bridge to buses %02X-%02X", f.m_secondary_bus, f.m_subordinate_bus);
        }
    }
}

void add_function(Address address, uint8_t parent) {
    if (count == kMaxFunctions) {
        ++the_stats.m_dropped;
        return;
    }
    Function& f = functions[count];
    f = Function{};
    f.m_address = address;
    f.m_vendor = read16(address, kVendorId);
    f.m_device = read16(address, kDeviceId);
    f.m_command = read16(address, kCommand);
    f.m_status = read16(address, kStatus);
    f.m_revision = read8(address, kRevision);
    f.m_prog_if = read8(address, kProgIf);
    f.m_subclass = read8(address, kSubclass);
    f.m_class = read8(address, kClassCode);
    const uint8_t header = read8(address, kHeaderType);
    f.m_header_layout = header & kHeaderLayoutMask;
    f.m_multifunction = (header & kHeaderMultiFunction) != 0;
    f.m_parent = parent;
    f.m_interrupt_pin = read8(address, kInterruptPin);
    f.m_interrupt_line = read8(address, kInterruptLine);
    if (f.m_interrupt_pin > 4) {
        f.m_interrupt_pin = kInterruptPinNone;  // reserved values: no pin
    }

    switch (static_cast<HeaderType>(f.m_header_layout)) {
    case HeaderType::kEndpoint:
        f.m_bar_count = kEndpointBarCount;
        f.m_subsystem_vendor = read16(address, kSubsystemVendorId);
        f.m_subsystem = read16(address, kSubsystemId);
        break;
    case HeaderType::kPciBridge:
        f.m_bar_count = kBridgeBarCount;
        f.m_secondary_bus = read8(address, kSecondaryBus);
        f.m_subordinate_bus = read8(address, kSubordinateBus);
        break;
    case HeaderType::kCardBusBridge:
        break;  // no BARs read: CardBus is not supported
    }
    read_bars(f);
    read_capabilities(f);

    const auto index = static_cast<uint8_t>(count);
    ++count;
    ++the_stats.m_functions;
    log_function(f);

    if (f.is_bridge()) {
        ++the_stats.m_bridges;
        if (f.m_secondary_bus == 0) {
            ++the_stats.m_unconfigured_bridges;
        } else if (!queue.push(f.m_secondary_bus, index)) {
            log::warn("pci:   bus %02X behind this bridge was reached before; not scanned twice",
                      f.m_secondary_bus);
        }
    }
}

void scan_bus(uint8_t bus, uint8_t parent) {
    ++the_stats.m_buses;
    for (uint8_t device = 0; device < kDevicesPerBus; ++device) {
        Address address{bus, device, 0};
        if (!present(address)) {
            continue;
        }
        const bool multifunction = (read8(address, kHeaderType) & kHeaderMultiFunction) != 0;
        const uint8_t function_count = multifunction ? kFunctionsPerDevice : 1;
        for (uint8_t function = 0; function < function_count; ++function) {
            address.m_function = function;
            if (function == 0 || present(address)) {
                add_function(address, parent);
            }
        }
    }
}

}  // namespace

void append_size(lib::FixedString<96>& out, uint64_t bytes) {
    constexpr lib::StringView kUnits[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    size_t unit = 0;
    while (unit + 1 < sizeof(kUnits) / sizeof(kUnits[0]) && bytes >= 1024 &&
           (bytes & 1023) == 0) {
        bytes >>= 10;
        ++unit;
    }
    out.append_format("%u %s", bytes, kUnits[unit]);
}

void enumerate() {
    VALK_ASSERT(!done, "pci: enumerate() called twice");
    done = true;
    if (access() == Access::kNone) {
        log::warn("pci: no configuration mechanism answered; no PCI devices");
        return;
    }
    log::info("pci: configuration access through %s, %u bytes per function",
              access_name(access()), config_space_size());

    // A multi-function host bridge at 00:00 means one root bus per function
    // (PCI-to-PCI Bridge Architecture 1.2, 3.2.5.6, as the BIOS writers' guides
    // describe it); otherwise bus 0 is the only root.
    const Address host{0, 0, 0};
    if (present(host) && (read8(host, kHeaderType) & kHeaderMultiFunction) != 0) {
        for (uint8_t function = 0; function < kFunctionsPerDevice; ++function) {
            if (present(Address{0, 0, function})) {
                static_cast<void>(queue.push(function, kNoParent));
            }
        }
    } else {
        static_cast<void>(queue.push(0, kNoParent));
    }
    while (!queue.empty()) {
        uint8_t bus = 0;
        uint8_t parent = kNoParent;
        queue.pop(bus, parent);
        scan_bus(bus, parent);
    }
    the_stats.m_refused_accesses = refused_access_count();
    log::info("pci: %u functions on %u bus%s, %u PCI-to-PCI bridges", the_stats.m_functions,
              the_stats.m_buses, the_stats.m_buses == 1 ? "" : "es", the_stats.m_bridges);
    if (the_stats.m_dropped != 0) {
        log::warn("pci: %u more functions not recorded (at most %u)", the_stats.m_dropped,
                  kMaxFunctions);
    }
}

bool enumerated() {
    return done;
}

size_t function_count() {
    return count;
}

const Function& function(size_t index) {
    VALK_ASSERT(index < count, "pci: no such function");
    return functions[index];
}

int32_t find(Address address) {
    for (size_t i = 0; i < count; ++i) {
        if (functions[i].m_address == address) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

Stats stats() {
    Stats copy = the_stats;
    copy.m_refused_accesses = refused_access_count();
    return copy;
}

lib::StringView display_name(const Function& function) {
    const lib::StringView model = device_name(function.m_vendor, function.m_device);
    return model.empty() ? class_name(function.m_class, function.m_subclass) : model;
}

}  // namespace valk::pci
