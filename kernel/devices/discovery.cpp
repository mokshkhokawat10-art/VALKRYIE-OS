// The devices ACPI describes and the block devices, in the device registry
// (ROADMAP 10.8): read from what the ACPI module, the APIC module and the
// storage registry found at boot; nothing here touches hardware.

#include <stddef.h>
#include <stdint.h>

#include "acpi/acpi.hpp"
#include "acpi/power.hpp"
#include "acpi/tables.hpp"
#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "core/log.hpp"
#include "devices/manager.hpp"
#include "devices_internal.hpp"
#include "drivers/block_device.hpp"
#include "interrupts/apic.hpp"
#include "interrupts/irq.hpp"
#include "interrupts/msi.hpp"
#include "lib/fixed_string.hpp"
#include "lib/string_view.hpp"
#include "storage/registry.hpp"

namespace valk::dev {

namespace {

[[nodiscard]] DeviceId add_described(lib::StringView name, lib::StringView description,
                                     drivers::DeviceClass device_class, State state,
                                     lib::StringView driver, lib::StringView status,
                                     DeviceId parent, Bus bus = Bus::kAcpi) {
    DeviceInfo info;
    info.m_parent = parent;
    info.m_bus = bus;
    info.m_class = device_class;
    info.m_state = state;
    copy_text(name, info.m_name);
    copy_text(description, info.m_description);
    copy_text(driver, info.m_driver);
    copy_text(status, info.m_status);
    return add_record(info);
}

void with_record(DeviceId id, auto change) {
    Record* const r = record(id);
    if (r != nullptr) {
        const arch::InterruptGuard guard;
        change(r->m_info);
    }
}

void add_processors(const acpi::Madt& madt, DeviceId parent) {
    const apic::Info lapic = apic::info();
    for (uint8_t i = 0; i < madt.m_cpu_count; ++i) {
        const acpi::MadtCpu& cpu = madt.m_cpus[i];
        lib::FixedString<kMaxName> name;
        name.format("cpu%u", i);
        lib::FixedString<kMaxDescription> description;
        description.format("Processor %u, %s ID %u", cpu.m_uid, cpu.m_x2apic ? "x2APIC" : "APIC",
                           cpu.m_apic_id);
        const bool boot = lapic.m_present && cpu.m_apic_id == lapic.m_id;
        const State state = boot ? State::kBound : State::kUnused;
        const lib::StringView status = boot ? lib::StringView{"the bootstrap processor: runs the "
                                                              "kernel"}
                                       : cpu.m_enabled
                                           ? lib::StringView{"not started: the kernel uses one "
                                                             "processor"}
                                           : lib::StringView{"disabled by the firmware"};
        static_cast<void>(add_described(name.view(), description.view(),
                                        drivers::DeviceClass::kProcessor, state,
                                        boot ? lib::StringView{"kernel"} : lib::StringView{},
                                        status, parent));
    }
}

void add_local_apic(DeviceId parent) {
    const apic::Info lapic = apic::info();
    if (!lapic.m_present) {
        return;
    }
    lib::FixedString<kMaxStatusText> status;
    if (lapic.m_enabled) {
        status.format("virtual-wire mode; MSI vectors 0x%02X-0x%02X", msi::kFirstVector,
                      msi::kLastVector);
    } else {
        status.append("not switched on: no MSI");
    }
    lib::FixedString<kMaxDescription> description;
    description.format("Local APIC %u (%s), version 0x%02X", lapic.m_id,
                       lapic.m_x2apic ? "x2APIC" : "xAPIC", lapic.m_version);
    const DeviceId id = add_described(
        "lapic0", description.view(), drivers::DeviceClass::kInterruptController,
        lapic.m_enabled ? State::kBound : State::kFailed, "apic", status.view(), parent);
    with_record(id, [&](DeviceInfo& info) {
        add_resource(info, ResourceKind::kMemory, lapic.m_base, 0x1000);
        info.m_interrupt_mode = lapic.m_enabled ? InterruptMode::kMsi : InterruptMode::kNone;
    });
}

void add_io_apics(const acpi::Madt& madt, DeviceId parent) {
    for (uint8_t i = 0; i < madt.m_io_apic_count; ++i) {
        const acpi::MadtIoApic& io = madt.m_io_apics[i];
        apic::IoApicInfo probe;
        const bool answered = apic::probe_io_apic(io.m_address, probe);
        lib::FixedString<kMaxName> name;
        name.format("ioapic%u", i);
        lib::FixedString<kMaxDescription> description;
        description.format("I/O APIC %u", io.m_id);
        lib::FixedString<kMaxStatusText> status;
        if (answered) {
            status.format("GSI %u-%u; not used: the 8259s deliver the lines", io.m_gsi_base,
                          io.m_gsi_base + probe.m_redirection_entries - 1);
        } else {
            status.append("its registers are not reachable");
        }
        const DeviceId id = add_described(name.view(), description.view(),
                                          drivers::DeviceClass::kInterruptController,
                                          answered ? State::kUnused : State::kFailed, {},
                                          status.view(), parent);
        with_record(id, [&](DeviceInfo& info) {
            add_resource(info, ResourceKind::kMemory, io.m_address, 0x1000);
        });
    }
}

void add_hpet(DeviceId parent) {
    const acpi::HpetInfo hpet = acpi::hpet();
    if (!hpet.m_present) {
        return;
    }
    const uint64_t khz = 1'000'000'000'000ull / hpet.m_period_fs;
    lib::FixedString<kMaxStatusText> status;
    status.format("%u timers, %u.%03u MHz; not used: the PIT is the tick", hpet.m_timers,
                  khz / 1000, khz % 1000);
    const DeviceId id =
        add_described("hpet0", "High Precision Event Timer", drivers::DeviceClass::kTimer,
                      State::kUnused, {}, status.view(), parent);
    with_record(id, [&](DeviceInfo& info) {
        add_resource(info, ResourceKind::kMemory, hpet.m_address, 0x400);
    });
}

void add_power(DeviceId parent) {
    const acpi::power::Info power = acpi::power::info();
    if (!power.m_available) {
        return;
    }
    lib::FixedString<kMaxStatusText> status;
    status.format("%s%s%s", power.m_sleep_states[5] ? "S5 soft-off" : "no S5",
                  power.m_power_button ? ", power button" : "",
                  power.m_reset_register ? ", reset register" : "");
    const DeviceId id = add_described("acpipm", "ACPI fixed hardware (PM1, PM timer)",
                                      drivers::DeviceClass::kPower, State::kBound, "acpi",
                                      status.view(), parent);
    with_record(id, [&](DeviceInfo& info) {
        add_resource(info, ResourceKind::kIoPorts, power.m_pm1a_event, power.m_pm1_event_length);
        add_resource(info, ResourceKind::kIoPorts, power.m_pm1a_control, 2);
        if (power.m_pm_timer != 0) {
            add_resource(info, ResourceKind::kIoPorts, power.m_pm_timer, 4);
        }
        if (power.m_gpe0 != 0) {
            add_resource(info, ResourceKind::kIoPorts, power.m_gpe0, power.m_gpe0_length);
        }
        if (power.m_sci_handled) {
            add_resource(info, ResourceKind::kIrq, power.m_sci_irq, 1);
            info.m_interrupt_mode = InterruptMode::kIrq;
            info.m_irq = power.m_sci_irq;
            info.m_vector = static_cast<uint8_t>(32 + power.m_sci_irq);
        }
    });
}

// The storage record called `name`, or null.
[[nodiscard]] Record* storage_record(lib::StringView name) {
    for (size_t i = 0; i < record_count(); ++i) {
        Record& r = record_at(i);
        if (r.m_info.m_bus == Bus::kStorage && lib::StringView{r.m_info.m_name} == name) {
            return &r;
        }
    }
    return nullptr;
}

// The device a block device hangs from: a partition from its disk (the name
// before its last 'p'), an ATA disk from the IDE controller, a disk of a PCI
// driver (VirtIO, AHCI: ROADMAP 11.7) from the function that registered it.
[[nodiscard]] DeviceId storage_parent(lib::StringView name,
                                      const drivers::block::BlockDevice& device,
                                      DeviceId ide_controller) {
    const drivers::block::Kind kind = device.info().m_kind;
    if (kind == drivers::block::Kind::kPartition) {
        size_t cut = name.size();
        while (cut > 0 && name[cut - 1] != 'p') {
            --cut;
        }
        if (cut > 1) {
            if (const Record* disk = storage_record(name.substr(0, cut - 1)); disk != nullptr) {
                return disk->m_info.m_id;
            }
        }
    }
    if (kind == drivers::block::Kind::kAtaPio && ide_controller != kNoDevice) {
        return ide_controller;
    }
    if (const DeviceId controller = controller_of(&device); controller != kNoDevice) {
        return controller;
    }
    return platform_node();
}

[[nodiscard]] lib::StringView storage_driver(drivers::block::Kind kind) {
    switch (kind) {
    case drivers::block::Kind::kAtaPio:
        return "ata";
    case drivers::block::Kind::kPartition:
        return "partition";
    case drivers::block::Kind::kRam:
        return "ramdisk";
    case drivers::block::Kind::kVirtio:
        return "virtio-blk";
    case drivers::block::Kind::kAhci:
        return "ahci";
    }
    return "block";
}

// Fills `info` for the registered device `entry`, its parent `parent`.
void describe_storage(const storage::DeviceEntry& entry, DeviceId parent, DeviceInfo& info) {
    const drivers::block::BlockDevice& device = *entry.m_device;
    const drivers::block::Kind kind = device.info().m_kind;
    info.m_bus = Bus::kStorage;
    info.m_class = drivers::DeviceClass::kStorage;
    info.m_state = State::kBound;
    info.m_parent = parent;
    copy_text(entry.m_name.view(), info.m_name);
    lib::FixedString<kMaxDescription> description;
    const uint64_t mib = (device.sector_count() * device.sector_size()) >> 20;
    if (kind == drivers::block::Kind::kPartition) {
        description.format("Partition \"%s\", %u MiB", device.info().m_model, mib);
    } else {
        description.format("%s \"%s\", %u MiB", drivers::block::kind_name(kind),
                           device.info().m_model, mib);
    }
    copy_text(description.view(), info.m_description);
    copy_text(storage_driver(kind), info.m_driver);
    info.m_interrupt_mode = kind == drivers::block::Kind::kAtaPio ? InterruptMode::kPolled
                                                                  : InterruptMode::kNone;
}

}  // namespace

void add_acpi_devices() {
    const DeviceId node = acpi_node();
    const acpi::Summary summary = acpi::summary();
    if (!summary.m_present) {
        with_record(node, [](DeviceInfo& info) {
            info.m_state = State::kAbsent;
            copy_text("no RSDP from the boot loader or the BIOS areas", info.m_status);
        });
    } else {
        lib::FixedString<kMaxDescription> description;
        description.format("ACPI %s tables, OEM \"%s\"", summary.m_revision >= 2 ? "2.0+" : "1.0",
                           lib::StringView{summary.m_oem_id});
        lib::FixedString<kMaxStatusText> status;
        status.format("%u tables through the %s", summary.m_table_count,
                      summary.m_xsdt ? "XSDT" : "RSDT");
        with_record(node, [&](DeviceInfo& info) {
            copy_text(description.view(), info.m_description);
            copy_text("acpi", info.m_driver);
            copy_text(status.view(), info.m_status);
        });
    }

    const acpi::Madt* const madt = acpi::madt();
    if (madt != nullptr) {
        add_processors(*madt, node);
    } else {
        static_cast<void>(add_described("cpu0", "Processor (no MADT)",
                                        drivers::DeviceClass::kProcessor, State::kBound, "kernel",
                                        "the bootstrap processor: runs the kernel",
                                        platform_node(), Bus::kPlatform));
    }
    add_local_apic(madt != nullptr ? node : platform_node());
    if (madt != nullptr) {
        add_io_apics(*madt, node);
    }
    add_hpet(node);
    add_power(node);
}

void sync_storage_devices() {
    VALK_ASSERT(!irq::in_interrupt(), "dev: sync_storage_devices() in interrupt context");
    // The IDE controller the ATA disks are on, if PCI has one.
    DeviceId ide = kNoDevice;
    for (size_t i = 0; i < record_count() && ide == kNoDevice; ++i) {
        const DeviceInfo& info = record_at(i).m_info;
        if (info.m_bus == Bus::kPci && info.m_class_code == 0x01 && info.m_subclass == 0x01) {
            ide = info.m_id;
        }
    }
    // Records whose device was unregistered (a detached controller's disks and
    // their partitions): absent. Records are never removed.
    for (size_t i = 0; i < record_count(); ++i) {
        Record& r = record_at(i);
        if (r.m_info.m_bus != Bus::kStorage || r.m_storage == 0) {
            continue;
        }
        storage::DeviceEntry entry;
        if (storage::lookup(r.m_storage, entry) != storage::Status::kOk) {
            const arch::InterruptGuard guard;
            r.m_storage = 0;
            r.m_interrupt_of = kNoDevice;
            r.m_info.m_state = State::kAbsent;
            r.m_info.m_interrupt_mode = InterruptMode::kNone;
            r.m_info.m_interrupts = 0;
            copy_text("unregistered: its controller's driver let it go", r.m_info.m_status);
        }
    }
    // Every registered device: its record, made or brought back (a disk
    // registered again after an attach keeps its name).
    for (size_t i = 0; i < storage::device_count(); ++i) {
        storage::DeviceEntry entry;
        if (!storage::device_at(i, entry) || entry.m_device == nullptr) {
            continue;
        }
        Record* existing = storage_record(entry.m_name.view());
        if (existing != nullptr && existing->m_storage == entry.m_id) {
            continue;  // up to date
        }
        DeviceInfo info;
        const DeviceId parent = storage_parent(entry.m_name.view(), *entry.m_device, ide);
        describe_storage(entry, parent, info);
        // A disk of a PCI driver is served by its controller's interrupt; a
        // partition by its disk's.
        DeviceId interrupt_of = kNoDevice;
        if (const Record* p = record(parent); p != nullptr) {
            interrupt_of = p->m_pci >= 0 ? parent : p->m_interrupt_of;
        }
        if (existing != nullptr) {
            const arch::InterruptGuard guard;
            info.m_id = existing->m_info.m_id;
            existing->m_info = info;
            existing->m_storage = entry.m_id;
            existing->m_interrupt_of = interrupt_of;
            continue;
        }
        const DeviceId id = add_record(info);
        if (id == kNoDevice) {
            log::warn("dev: registry full; block device %s not recorded", entry.m_name.view());
            continue;
        }
        Record* const r = record(id);
        const arch::InterruptGuard guard;
        r->m_storage = entry.m_id;
        r->m_interrupt_of = interrupt_of;
    }
}

}  // namespace valk::dev
