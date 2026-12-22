// PCI functions in the device registry and their drivers (ROADMAP 10.7, 10.8):
// the PciDevice each driver is given, binding, the late start, and the
// management operations attach and detach. Since ROADMAP 11: BARs above 4 GiB
// (11.1), waiting for a device's completions (11.6) and the disks a driver
// registers (11.7).

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "core/log.hpp"
#include "devices/manager.hpp"
#include "devices_internal.hpp"
#include "drivers/block_device.hpp"
#include "drivers/driver.hpp"
#include "drivers/partition.hpp"
#include "drivers/pit.hpp"
#include "interrupts/irq.hpp"
#include "lib/fixed_string.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "memory/address.hpp"
#include "memory/mmio.hpp"
#include "memory/phys_map.hpp"
#include "memory/pmm.hpp"
#include "net/net.hpp"
#include "pci/config.hpp"
#include "pci/ids.hpp"
#include "pci/interrupts.hpp"
#include "pci/pci.hpp"
#include "process/scheduler.hpp"
#include "storage/partitions.hpp"
#include "storage/registry.hpp"
#include "time/timer.hpp"

namespace valk::dev {

namespace {

constexpr uint64_t kPageSize = 4096;
// How long wait_until() sleeps before it looks at the device again although no
// wake-up came: with an interrupt it only covers a lost one; without one (no
// MSI, no routed INTx) it is how completions are found.
constexpr uint64_t kWaitSliceMs = 100;
constexpr uint64_t kPolledSliceMs = 10;

[[nodiscard]] drivers::Status from_interrupt_status(pci::InterruptStatus status) {
    switch (status) {
    case pci::InterruptStatus::kOk:
        return drivers::Status::kOk;
    case pci::InterruptStatus::kBusy:
        return drivers::Status::kBusy;
    default:
        return drivers::Status::kNoInterrupt;
    }
}

[[nodiscard]] pci::InterruptMode to_pci_mode(drivers::InterruptKind kind) {
    switch (kind) {
    case drivers::InterruptKind::kNone:
        return pci::InterruptMode::kNone;
    case drivers::InterruptKind::kIntx:
        return pci::InterruptMode::kIntx;
    case drivers::InterruptKind::kMsi:
        return pci::InterruptMode::kMsi;
    case drivers::InterruptKind::kMsiX:
        return pci::InterruptMode::kMsiX;
    }
    return pci::InterruptMode::kNone;
}

[[nodiscard]] drivers::InterruptKind to_kind(pci::InterruptMode mode) {
    switch (mode) {
    case pci::InterruptMode::kNone:
        return drivers::InterruptKind::kNone;
    case pci::InterruptMode::kIntx:
        return drivers::InterruptKind::kIntx;
    case pci::InterruptMode::kMsi:
        return drivers::InterruptKind::kMsi;
    case pci::InterruptMode::kMsiX:
        return drivers::InterruptKind::kMsiX;
    }
    return drivers::InterruptKind::kNone;
}

// What a driver of one PCI function is given (drivers/driver.hpp). It keeps
// track of what the driver took, so that a failed attach() or a detach()
// leaves nothing behind.
class PciContext final : public drivers::PciDevice {
public:
    constexpr PciContext() = default;

    void bind(size_t index, DeviceId id) {
        const pci::Function& f = pci::function(index);
        m_index = index;
        m_id = id;
        m_address = f.m_address;
        m_identity = drivers::PciIdentity{f.m_vendor,     f.m_device,        f.m_subsystem_vendor,
                                          f.m_subsystem,  f.m_class,         f.m_subclass,
                                          f.m_prog_if,    f.m_revision,      f.m_address.m_bus,
                                          f.m_address.m_device, f.m_address.m_function};
        lib::FixedString<kMaxName> name;
        name.format("%02X:%02X.%u", f.m_address.m_bus, f.m_address.m_device,
                    f.m_address.m_function);
        copy_text(name.view(), m_name);
        m_capability_count = f.m_capability_count;
        for (uint8_t i = 0; i < f.m_capability_count; ++i) {
            m_capabilities[i] = drivers::PciCapability{f.m_capabilities[i].m_id,
                                                       f.m_capabilities[i].m_offset};
        }
    }

    [[nodiscard]] const drivers::PciIdentity& identity() const override { return m_identity; }
    [[nodiscard]] lib::StringView name() const override { return lib::StringView{m_name}; }

    [[nodiscard]] lib::Span<const drivers::PciCapability> capabilities() const override {
        return lib::Span<const drivers::PciCapability>{m_capabilities, m_capability_count};
    }

    [[nodiscard]] uint8_t read8(uint16_t offset) const override {
        return pci::read8(m_address, offset);
    }
    [[nodiscard]] uint16_t read16(uint16_t offset) const override {
        return pci::read16(m_address, offset);
    }
    [[nodiscard]] uint32_t read32(uint16_t offset) const override {
        return pci::read32(m_address, offset);
    }
    void write8(uint16_t offset, uint8_t value) override { pci::write8(m_address, offset, value); }
    void write16(uint16_t offset, uint16_t value) override {
        pci::write16(m_address, offset, value);
    }
    void write32(uint16_t offset, uint32_t value) override {
        pci::write32(m_address, offset, value);
    }

    [[nodiscard]] drivers::Status map_bar(uint8_t index, drivers::BarMapping& out) override {
        const pci::Function& f = pci::function(m_index);
        if (index >= f.m_bar_count) {
            return drivers::Status::kNoResources;
        }
        const pci::Bar& bar = f.m_bars[index];
        if (bar.m_kind == pci::BarKind::kNone || bar.m_base == 0) {
            return drivers::Status::kNoResources;
        }
        out = drivers::BarMapping{};
        out.m_bus_address = bar.m_base;
        out.m_size = bar.m_size;
        out.m_prefetchable = bar.m_prefetchable;
        if (bar.m_kind == pci::BarKind::kIo) {
            if (bar.m_base > 0xFFFF) {
                return drivers::Status::kNoResources;
            }
            out.m_type = drivers::BarType::kIo;
            out.m_io_base = static_cast<uint16_t>(bar.m_base);
            set_command(pci::kCommandIoSpace, 0);
            return drivers::Status::kOk;
        }
        // The direct map below 4 GiB; above it an uncached mapping of its own
        // (ROADMAP 11.1), logged once, the first time.
        mm::VirtAddr virt;
        bool mapped = false;
        if (!mm::map_mmio(mm::PhysAddr{bar.m_base}, bar.m_size, virt, &mapped)) {
            log::warn("dev: %s: BAR%u at 0x%X (%u KiB) cannot be mapped", lib::StringView{m_name},
                      index, bar.m_base, bar.m_size >> 10);
            return drivers::Status::kNoResources;
        }
        if (mapped && (m_logged_bars & (1u << index)) == 0) {
            m_logged_bars |= static_cast<uint8_t>(1u << index);
            log::info("dev: %s: BAR%u at 0x%X, above the 4 GiB direct map: %u KiB mapped "
                      "uncached at 0x%016X",
                      lib::StringView{m_name}, index, bar.m_base, bar.m_size >> 10, virt.value());
        }
        out.m_type = drivers::BarType::kMemory;
        out.m_mmio = arch::MmioWindow{virt.as_ptr<volatile uint8_t>(),
                                      static_cast<size_t>(bar.m_size)};
        set_command(pci::kCommandMemorySpace, 0);
        return drivers::Status::kOk;
    }

    void set_bus_master(bool enabled) override {
        if (enabled) {
            set_command(pci::kCommandBusMaster, 0);
        } else {
            set_command(0, pci::kCommandBusMaster);
        }
    }

    [[nodiscard]] drivers::Status request_interrupt(drivers::InterruptHandler handler,
                                                    void* context, drivers::InterruptKind best,
                                                    drivers::InterruptKind& granted) override {
        pci::InterruptRoute route;
        const pci::InterruptStatus status = pci::request_interrupt(
            m_index, handler, context, lib::StringView{m_name}, to_pci_mode(best), route);
        if (status != pci::InterruptStatus::kOk) {
            return from_interrupt_status(status);
        }
        granted = to_kind(route.m_mode);
        if (route.m_mode == pci::InterruptMode::kIntx) {
            note_resource(ResourceKind::kIrq, route.m_irq);
        } else {
            note_resource(ResourceKind::kMsiVector, route.m_vector);
        }
        return drivers::Status::kOk;
    }

    void release_interrupt() override {
        pci::release_interrupt(m_index);
        drop_interrupt_resources();
    }

    [[nodiscard]] uint8_t interrupt_vector() const override {
        return pci::interrupt_use(m_index).m_route.m_vector;
    }

    [[nodiscard]] drivers::Status allocate_dma(size_t bytes, drivers::DmaBuffer& out) override {
        Dma* slot = nullptr;
        for (Dma& dma : m_dma) {
            if (dma.m_frames == 0) {
                slot = &dma;
                break;
            }
        }
        const size_t frames = bytes == 0 ? 1 : (bytes + kPageSize - 1) / kPageSize;
        mm::PhysAddr phys;
        if (slot == nullptr || !pmm::alloc_frames(frames, kPageSize, phys)) {
            return drivers::Status::kNoResources;
        }
        mm::VirtAddr virt;
        if (!mm::phys_to_virt(phys, frames * kPageSize, virt)) {
            pmm::free_frames(phys, frames);
            return drivers::Status::kNoResources;
        }
        uint8_t* const bytes_at = virt.as_ptr<uint8_t>();
        for (size_t i = 0; i < frames * kPageSize; ++i) {
            bytes_at[i] = 0;
        }
        *slot = Dma{phys.value(), frames};
        out = drivers::DmaBuffer{phys.value(), lib::Span<uint8_t>{bytes_at, frames * kPageSize}};
        return drivers::Status::kOk;
    }

    void free_dma(drivers::DmaBuffer& buffer) override {
        for (Dma& dma : m_dma) {
            if (dma.m_frames != 0 && dma.m_phys == buffer.m_bus_address) {
                pmm::free_frames(mm::PhysAddr{dma.m_phys}, dma.m_frames);
                dma = Dma{};
                buffer = drivers::DmaBuffer{};
                return;
            }
        }
    }

    void sleep_ms(uint32_t ms) override { sched::sleep_ms(ms); }

    [[nodiscard]] bool wait_until(drivers::WaitCondition done, void* context,
                                  uint32_t timeout_ms) override {
        VALK_ASSERT(done != nullptr && !irq::in_interrupt(), "dev: wait_until() misused");
        if (sched::running() && sched::current_id() != 0 && arch::interrupts_enabled()) {
            // Declared first: if the process ended meanwhile, the thread ends
            // when this goes, after the request is through (scheduler.hpp).
            const sched::TerminationHold hold;
            const bool interrupt = pci::interrupt_use(m_index).m_route.m_mode !=
                                   pci::InterruptMode::kNone;
            const uint64_t slice_ms = interrupt ? kWaitSliceMs : kPolledSliceMs;
            const uint64_t start = timer::uptime_ms();
            const arch::InterruptGuard guard;
            for (;;) {
                if (done(context)) {
                    return true;
                }
                const uint64_t waited = timer::uptime_ms() - start;
                if (waited >= timeout_ms) {
                    return false;
                }
                const uint64_t left = timeout_ms - waited;
                static_cast<void>(sched::wait_for(m_waiters, left < slice_ms ? left : slice_ms));
            }
        }
        // Polled: at boot, or with interrupts off. The PIT's counter runs anyway.
        drivers::pit::Stopwatch watch;
        watch.start();
        const uint64_t limit_us = uint64_t{timeout_ms} * 1000;
        for (;;) {
            {
                const arch::InterruptGuard guard;
                if (done(context)) {
                    return true;
                }
            }
            if (watch.elapsed_us() >= limit_us) {
                const arch::InterruptGuard guard;
                return done(context);
            }
            arch::cpu_relax();
        }
    }

    void wake_waiters() override { sched::wake_all(m_waiters); }

    [[nodiscard]] drivers::Status add_disk(drivers::block::BlockDevice& disk,
                                           lib::StringView& name) override {
        VALK_ASSERT(!irq::in_interrupt(), "dev: add_disk() in interrupt context");
        // The disk's slot: the one it had before a detach, else a free one.
        Disk* slot = nullptr;
        for (Disk& d : m_disks) {
            if (d.m_device == &disk) {
                slot = &d;
                break;
            }
        }
        if (slot == nullptr) {
            for (Disk& d : m_disks) {
                if (d.m_device == nullptr) {
                    slot = &d;
                    break;
                }
            }
        }
        if (slot == nullptr || slot->m_id != storage::kNoDevice) {
            return drivers::Status::kNoResources;
        }
        storage::DeviceId id = storage::kNoDevice;
        drivers::block::Status device_status = drivers::block::Status::kOk;
        const storage::Status status =
            slot->m_name[0] != '\0'
                ? storage::register_device(disk, lib::StringView{slot->m_name}, id, device_status)
                : storage::register_device(disk, id, device_status);
        if (status != storage::Status::kOk) {
            log::warn("dev: %s: disk not registered: %s (%s)", lib::StringView{m_name},
                      storage::status_name(status), drivers::block::status_name(device_status));
            return status == storage::Status::kInitFailed ? drivers::Status::kDeviceError
                                                          : drivers::Status::kNoResources;
        }
        storage::DeviceEntry entry;
        if (storage::lookup(id, entry) == storage::Status::kOk) {
            copy_text(entry.m_name.view(), slot->m_name);
        }
        slot->m_device = &disk;
        slot->m_id = id;
        name = lib::StringView{slot->m_name};
        return drivers::Status::kOk;
    }

    [[nodiscard]] drivers::Status remove_disks() override {
        VALK_ASSERT(!irq::in_interrupt(), "dev: remove_disks() in interrupt context");
        // All or nothing: every disk and partition free first.
        for (const Disk& d : m_disks) {
            if (d.m_id != storage::kNoDevice && disk_in_use(d)) {
                return drivers::Status::kBusy;
            }
        }
        for (Disk& d : m_disks) {
            if (d.m_id == storage::kNoDevice) {
                continue;
            }
            if (storage::remove_partitions(d.m_id) != storage::Status::kOk ||
                storage::unregister_device(d.m_id) != storage::Status::kOk) {
                return drivers::Status::kBusy;  // taken in between: the rest stays
            }
            log::info("dev: %s: disk %s unregistered", lib::StringView{m_name},
                      lib::StringView{d.m_name});
            d.m_id = storage::kNoDevice;  // the name and the object stay for a later attach
        }
        return drivers::Status::kOk;
    }

    [[nodiscard]] drivers::Status add_netif(drivers::net::NetDevice& device,
                                            lib::StringView& name) override {
        VALK_ASSERT(!irq::in_interrupt(), "dev: add_netif() in interrupt context");
        drivers::net::NetDevice** slot = nullptr;
        for (drivers::net::NetDevice*& n : m_netifs) {
            if (n == nullptr || n == &device) {
                slot = &n;
                break;
            }
        }
        if (slot == nullptr) {
            return drivers::Status::kNoResources;
        }
        if (net::register_device(device, name) != net::Status::kOk) {
            return drivers::Status::kNoResources;
        }
        *slot = &device;
        return drivers::Status::kOk;
    }

    void remove_netifs() override {
        VALK_ASSERT(!irq::in_interrupt(), "dev: remove_netifs() in interrupt context");
        for (drivers::net::NetDevice*& n : m_netifs) {
            if (n != nullptr) {
                net::unregister_device(*n);
                n = nullptr;
            }
        }
    }

    void set_status(lib::StringView text) override {
        Record* const r = record(m_id);
        if (r != nullptr) {
            const arch::InterruptGuard guard;
            copy_text(text, r->m_info.m_status);
        }
    }

    void log_line(lib::StringView text) override {
        VALK_ASSERT(!irq::in_interrupt(), "dev: log_line() in interrupt context");
        log::info("dev: %s: %s", lib::StringView{m_name}, text);
    }

    // Whatever the driver still holds: its disks, its interrupt, its DMA memory.
    // Disks in use cannot be taken away; the driver refused its detach() then.
    void release_all() {
        static_cast<void>(remove_disks());
        remove_netifs();  // ROADMAP 12.2
        release_interrupt();
        for (Dma& dma : m_dma) {
            if (dma.m_frames != 0) {
                pmm::free_frames(mm::PhysAddr{dma.m_phys}, dma.m_frames);
                dma = Dma{};
            }
        }
    }

    [[nodiscard]] DeviceId id() const { return m_id; }

    // Whether this function's driver registered `device` (now or before).
    [[nodiscard]] bool owns_disk(const drivers::block::BlockDevice* device) const {
        for (const Disk& d : m_disks) {
            if (d.m_device != nullptr && d.m_device == device) {
                return true;
            }
        }
        return false;
    }

private:
    struct Dma {
        uint64_t m_phys = 0;
        size_t m_frames = 0;
    };

    struct Disk {
        drivers::block::BlockDevice* m_device = nullptr;  // kept after removal: same name again
        storage::DeviceId m_id = storage::kNoDevice;       // registered now
        char m_name[storage::kMaxNameLength + 1] = {};
    };

    // Whether `d`, or a partition of it, is open for anything but the
    // partitions' own hold on their disk.
    [[nodiscard]] static bool disk_in_use(const Disk& d) {
        const arch::InterruptGuard guard;
        uint32_t partitions = 0;
        uint32_t disk_users = 0;
        storage::DeviceEntry entry;
        for (size_t i = 0; storage::device_at(i, entry); ++i) {
            if (entry.m_id == d.m_id) {
                disk_users = entry.m_users;
                continue;
            }
            if (entry.m_device->info().m_kind == drivers::block::Kind::kPartition &&
                static_cast<const drivers::block::Partition*>(entry.m_device)->parent() ==
                    d.m_device) {
                ++partitions;
                if (entry.m_users != 0) {
                    return true;
                }
            }
        }
        return disk_users > partitions;
    }

    void set_command(uint16_t set, uint16_t clear) {
        const uint16_t command = pci::read16(m_address, pci::kCommand);
        pci::write16(m_address, pci::kCommand, static_cast<uint16_t>((command | set) & ~clear));
    }

    // The interrupt the driver got, among the record's resources.
    void note_resource(ResourceKind kind, uint64_t value) {
        Record* const r = record(m_id);
        if (r != nullptr) {
            const arch::InterruptGuard guard;
            add_resource(r->m_info, kind, value, 1);
        }
    }

    void drop_interrupt_resources() {
        Record* const r = record(m_id);
        if (r == nullptr) {
            return;
        }
        const arch::InterruptGuard guard;
        DeviceInfo& info = r->m_info;
        uint8_t kept = 0;
        for (uint8_t i = 0; i < info.m_resource_count; ++i) {
            const Resource resource = info.m_resources[i];
            // The interrupt resources a driver got (PCI records list none of their own).
            if (resource.m_kind == ResourceKind::kMsiVector ||
                resource.m_kind == ResourceKind::kIrq) {
                continue;
            }
            info.m_resources[kept++] = resource;
        }
        info.m_resource_count = kept;
    }

    size_t m_index = 0;
    DeviceId m_id = kNoDevice;
    pci::Address m_address;
    drivers::PciIdentity m_identity;
    char m_name[kMaxName + 1] = {};
    Dma m_dma[kMaxDmaBuffers] = {};
    drivers::PciCapability m_capabilities[pci::kMaxCapabilities] = {};
    uint8_t m_capability_count = 0;
    uint8_t m_logged_bars = 0;  // BARs whose uncached mapping was logged
    sched::WaitQueue m_waiters;
    Disk m_disks[kMaxDisks] = {};
    drivers::net::NetDevice* m_netifs[kMaxNetifs] = {};  // ROADMAP 12.2
};

constinit PciContext contexts[pci::kMaxFunctions] = {};
constinit DeviceId records_of_functions[pci::kMaxFunctions] = {};
constinit bool late_pending = false;

// The record in front of a function: its bridge's, or the PCI node.
[[nodiscard]] DeviceId parent_of(const pci::Function& f) {
    if (f.m_parent != pci::kNoParent) {
        const DeviceId bridge = records_of_functions[f.m_parent];
        if (bridge != kNoDevice) {
            return bridge;
        }
    }
    return pci_node();
}

void describe(const pci::Function& f, DeviceInfo& info) {
    const lib::StringView vendor = pci::vendor_name(f.m_vendor);
    const lib::StringView model = pci::device_name(f.m_vendor, f.m_device);
    lib::FixedString<kMaxDescription> text;
    if (!model.empty()) {
        text.format("%s %s", vendor.empty() ? lib::StringView{"Unknown"} : vendor, model);
    } else {
        text.format("%s %s", vendor.empty() ? lib::StringView{"Unknown"} : vendor,
                    pci::class_name(f.m_class, f.m_subclass));
    }
    copy_text(text.view(), info.m_description);
}

// Offers the device of `r` to the drivers, in table order. Under the lock.
void try_bind(Record& r) {
    PciContext& context = contexts[r.m_pci];
    const drivers::PciIdentity& id = context.identity();
    bool matched = false;
    lib::FixedString<kMaxStatusText> refused;
    for (size_t i = 0; i < driver_count(); ++i) {
        drivers::Driver& driver = driver_at(i);
        if (!drivers::matches_any(driver.pci_matches(), id)) {
            continue;
        }
        matched = true;
        context.set_status({});
        const drivers::Status status = driver.attach(context);
        if (status == drivers::Status::kOk) {
            const arch::InterruptGuard guard;
            r.m_driver = &driver;
            r.m_info.m_state = State::kBound;
            r.m_info.m_can_detach = driver.can_detach();
            r.m_info.m_can_attach = false;
            copy_text(driver.name(), r.m_info.m_driver);
            if (r.m_info.m_status[0] == '\0') {
                copy_text(driver.description(), r.m_info.m_status);
            }
            if (driver.has_start()) {
                late_pending = true;
            }
            return;
        }
        // Not bound: nothing the driver took stays taken.
        context.release_all();
        if (r.m_info.m_status[0] == '\0') {
            refused.format("%s: %s", driver.name(), drivers::status_name(status));
        } else {
            refused.format("%s: %s", driver.name(), lib::StringView{r.m_info.m_status});
        }
        if (status != drivers::Status::kNotSupported) {
            const arch::InterruptGuard guard;
            r.m_info.m_state = State::kFailed;
            copy_text(driver.name(), r.m_info.m_driver);
            copy_text(refused.view(), r.m_info.m_status);
            r.m_info.m_can_attach = true;
            return;
        }
    }
    const arch::InterruptGuard guard;
    r.m_driver = nullptr;
    r.m_info.m_can_detach = false;
    r.m_info.m_can_attach = matched;
    if (matched) {
        r.m_info.m_state = State::kUnsupported;
        copy_text(refused.view(), r.m_info.m_status);
    } else {
        r.m_info.m_state = State::kNoDriver;
        copy_text(no_driver_text(id.m_class, id.m_subclass, id.m_prog_if), r.m_info.m_status);
    }
}

void log_binding(const Record& r) {
    const DeviceInfo& info = r.m_info;
    if (info.m_state == State::kBound) {
        log::info("dev: %s bound to %s: %s", lib::StringView{info.m_name},
                  lib::StringView{info.m_driver}, lib::StringView{info.m_status});
    } else {
        log::info("dev: %s %s: %s", lib::StringView{info.m_name}, state_name(info.m_state),
                  lib::StringView{info.m_status});
    }
}

// start() of a bound driver, under the lock; with interrupts on.
void run_start(Record& r) {
    if (r.m_driver == nullptr || !r.m_driver->has_start()) {
        return;
    }
    PciContext& context = contexts[r.m_pci];
    const drivers::Status status = r.m_driver->start(context);
    if (status != drivers::Status::kOk) {
        // The driver keeps the device: it is bound but does not work. Its
        // status line, set by start(), says why.
        const arch::InterruptGuard guard;
        r.m_info.m_state = State::kFailed;
        if (r.m_info.m_status[0] == '\0') {
            copy_text(drivers::status_name(status), r.m_info.m_status);
        }
    }
}

void late_thread(void*) {
    for (size_t i = 0; i < record_count(); ++i) {
        Record& r = record_at(i);
        if (r.m_pci < 0 || r.m_info.m_state != State::kBound || r.m_driver == nullptr ||
            !r.m_driver->has_start()) {
            continue;
        }
        {
            const Locked locked;
            run_start(r);
        }
        log::info("dev: %s started (%s): %s", lib::StringView{r.m_info.m_name},
                  lib::StringView{r.m_info.m_driver}, lib::StringView{r.m_info.m_status});
    }
}

}  // namespace

DeviceId pci_record(size_t index) {
    return index < pci::kMaxFunctions ? records_of_functions[index] : kNoDevice;
}

DeviceId controller_of(const drivers::block::BlockDevice* disk) {
    for (size_t i = 0; i < pci::function_count() && i < pci::kMaxFunctions; ++i) {
        if (contexts[i].owns_disk(disk)) {
            return records_of_functions[i];
        }
    }
    return kNoDevice;
}

void add_pci_functions() {
    for (size_t i = 0; i < pci::function_count(); ++i) {
        const pci::Function& f = pci::function(i);
        DeviceInfo info;
        info.m_parent = parent_of(f);
        info.m_bus = Bus::kPci;
        info.m_class = drivers::pci_device_class(f.m_class, f.m_subclass);
        info.m_state = State::kNoDriver;
        info.m_vendor = f.m_vendor;
        info.m_device = f.m_device;
        info.m_class_code = f.m_class;
        info.m_subclass = f.m_subclass;
        info.m_prog_if = f.m_prog_if;
        info.m_revision = f.m_revision;
        info.m_pci_bus = f.m_address.m_bus;
        info.m_pci_device = f.m_address.m_device;
        info.m_pci_function = f.m_address.m_function;
        lib::FixedString<kMaxName> name;
        name.format("%02X:%02X.%u", f.m_address.m_bus, f.m_address.m_device,
                    f.m_address.m_function);
        copy_text(name.view(), info.m_name);
        describe(f, info);
        for (uint8_t b = 0; b < f.m_bar_count; ++b) {
            const pci::Bar& bar = f.m_bars[b];
            if (bar.m_kind != pci::BarKind::kNone) {
                add_resource(info,
                             bar.m_kind == pci::BarKind::kIo ? ResourceKind::kIoPorts
                                                             : ResourceKind::kMemory,
                             bar.m_base, bar.m_size);
            }
        }
        if (f.is_bridge() && f.m_secondary_bus != 0) {
            add_resource(info, ResourceKind::kBusRange, f.m_secondary_bus,
                         uint64_t{f.m_subordinate_bus} - f.m_secondary_bus + 1);
        }
        const DeviceId id = add_record(info, static_cast<int32_t>(i));
        if (id == kNoDevice) {
            log::warn("dev: registry full; PCI function %s not recorded", name.view());
            continue;
        }
        records_of_functions[i] = id;
        contexts[i].bind(i, id);
    }
}

void bind_drivers() {
    const Locked locked;
    for (size_t i = 0; i < record_count(); ++i) {
        Record& r = record_at(i);
        if (r.m_pci < 0 || r.m_info.m_state == State::kBound) {
            continue;
        }
        try_bind(r);
        log_binding(r);
    }
}

bool start_late_thread() {
    if (!late_pending) {
        return true;
    }
    sched::ThreadId id = 0;
    return sched::spawn("devices", &late_thread, nullptr, id);
}

DeviceId find_by_memory(uint64_t address) {
    for (size_t i = 0; i < pci::function_count(); ++i) {
        const pci::Function& f = pci::function(i);
        for (uint8_t b = 0; b < f.m_bar_count; ++b) {
            const pci::Bar& bar = f.m_bars[b];
            const bool memory =
                bar.m_kind == pci::BarKind::kMemory32 || bar.m_kind == pci::BarKind::kMemory64;
            if (memory && bar.m_base != 0 && address >= bar.m_base &&
                address - bar.m_base < bar.m_size) {
                return records_of_functions[i];
            }
        }
    }
    return kNoDevice;
}

Status detach(DeviceId id) {
    VALK_ASSERT(!irq::in_interrupt(), "dev: detach() in interrupt context");
    const Locked locked;
    Record* const r = record(id);
    if (r == nullptr) {
        return Status::kNotFound;
    }
    if (r->m_pci < 0) {
        return Status::kNotSupported;
    }
    if (r->m_driver == nullptr) {
        return Status::kNotBound;
    }
    if (!r->m_driver->can_detach()) {
        return Status::kNotSupported;
    }
    PciContext& context = contexts[r->m_pci];
    const drivers::Status status = r->m_driver->detach(context);
    if (status != drivers::Status::kOk) {
        return Status::kDriverError;
    }
    context.release_all();
    const arch::InterruptGuard guard;
    r->m_driver = nullptr;
    r->m_info.m_state = State::kDetached;
    r->m_info.m_can_detach = false;
    r->m_info.m_can_attach = true;
    r->m_info.m_interrupts = 0;
    return Status::kOk;
}

Status attach(DeviceId id) {
    VALK_ASSERT(!irq::in_interrupt(), "dev: attach() in interrupt context");
    const Locked locked;
    Record* const r = record(id);
    if (r == nullptr) {
        return Status::kNotFound;
    }
    if (r->m_pci < 0) {
        return Status::kNotSupported;
    }
    if (r->m_driver != nullptr) {
        return Status::kAlreadyBound;
    }
    try_bind(*r);
    log_binding(*r);
    if (r->m_info.m_state == State::kNoDriver) {
        return Status::kNoDriver;
    }
    if (r->m_info.m_state != State::kBound) {
        return Status::kDriverError;
    }
    run_start(*r);
    log::info("dev: %s: %s", lib::StringView{r->m_info.m_name},
              lib::StringView{r->m_info.m_status});
    return r->m_info.m_state == State::kBound ? Status::kOk : Status::kDriverError;
}

}  // namespace valk::dev
