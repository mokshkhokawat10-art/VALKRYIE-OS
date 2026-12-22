// The device registry's records (ROADMAP 10.8, include/devices/manager.hpp).

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "devices/manager.hpp"
#include "devices_internal.hpp"
#include "drivers/block_device.hpp"
#include "interrupts/irq.hpp"
#include "lib/fixed_string.hpp"
#include "pci/interrupts.hpp"
#include "process/scheduler.hpp"
#include "storage/registry.hpp"

namespace valk::dev {

namespace {

constinit Record records[kMaxDevices] = {};
constinit size_t used = 0;
constinit bool initialized = false;
constinit DeviceId the_platform = kNoDevice;
constinit DeviceId the_acpi = kNoDevice;
constinit DeviceId the_pci = kNoDevice;

// The sleeping lock: one holder, the others wait on the queue.
constinit bool held = false;
constinit sched::WaitQueue lock_waiters = {};

[[nodiscard]] DeviceId add_node(lib::StringView name, lib::StringView description, Bus bus,
                                DeviceId parent) {
    DeviceInfo info;
    info.m_parent = parent;
    info.m_bus = bus;
    info.m_class = drivers::DeviceClass::kSystem;
    info.m_state = State::kBound;
    copy_text(name, info.m_name);
    copy_text(description, info.m_description);
    copy_text("kernel", info.m_driver);
    return add_record(info);
}

[[nodiscard]] const Record* record_or_null(DeviceId id) {
    return id == kNoDevice || id > used ? nullptr : &records[id - 1];
}

// A PCI function's interrupt, as the PCI module keeps it, into `out`.
void refresh_pci_interrupt(int32_t pci_index, DeviceInfo& out) {
    const pci::InterruptUse use = pci::interrupt_use(static_cast<size_t>(pci_index));
    switch (use.m_route.m_mode) {
    case pci::InterruptMode::kNone:
        out.m_interrupt_mode = InterruptMode::kNone;
        break;
    case pci::InterruptMode::kIntx:
        out.m_interrupt_mode = InterruptMode::kIntx;
        break;
    case pci::InterruptMode::kMsi:
        out.m_interrupt_mode = InterruptMode::kMsi;
        break;
    case pci::InterruptMode::kMsiX:
        out.m_interrupt_mode = InterruptMode::kMsiX;
        break;
    }
    if (use.m_route.m_mode != pci::InterruptMode::kNone) {
        out.m_irq = use.m_route.m_mode == pci::InterruptMode::kIntx ? use.m_route.m_irq : 0xFF;
        out.m_vector = use.m_route.m_vector;
        out.m_interrupts = use.m_count;
    }
}

// A registered block device's status line, from its counters (ROADMAP 11.7).
void refresh_storage(const Record& record, DeviceInfo& out) {
    storage::DeviceEntry entry;
    if (storage::lookup(record.m_storage, entry) != storage::Status::kOk ||
        entry.m_device == nullptr) {
        return;
    }
    const drivers::block::BlockDevice& device = *entry.m_device;
    const drivers::block::Stats s = device.stats();
    // Short: the Device Manager's details pane is about 44 columns wide. The
    // size is in the description.
    lib::FixedString<kMaxStatusText> text;
    text.format("%u reads, %u writes, %u errors%s", s.m_reads, s.m_writes, s.m_errors,
                device.read_only() ? lib::StringView{"; read-only"} : "");
    copy_text(text.view(), out.m_status);
    // The controller's interrupt (shared by its disks and their partitions).
    if (const Record* controller = record_or_null(record.m_interrupt_of);
        controller != nullptr && controller->m_pci >= 0) {
        refresh_pci_interrupt(controller->m_pci, out);
    }
}

// The live part of a copy: the interrupt counters, read where they are kept.
void refresh(const Record& record, DeviceInfo& out) {
    if (record.m_pci >= 0) {
        refresh_pci_interrupt(record.m_pci, out);
        return;
    }
    if (record.m_info.m_bus == Bus::kStorage && record.m_storage != 0) {
        refresh_storage(record, out);
        if (out.m_interrupt_mode != InterruptMode::kPolled) {
            return;
        }
    }
    if ((out.m_interrupt_mode == InterruptMode::kIrq ||
         out.m_interrupt_mode == InterruptMode::kPolled) &&
        out.m_irq < 16) {
        out.m_interrupts = irq::stats(out.m_irq).m_handled;
    }
}

}  // namespace

lib::StringView bus_name(Bus bus) {
    switch (bus) {
    case Bus::kRoot:
        return "root";
    case Bus::kPlatform:
        return "platform";
    case Bus::kAcpi:
        return "ACPI";
    case Bus::kPci:
        return "PCI";
    case Bus::kStorage:
        return "storage";
    }
    return "unknown";
}

lib::StringView state_name(State state) {
    switch (state) {
    case State::kBound:
        return "bound";
    case State::kNoDriver:
        return "no driver";
    case State::kUnsupported:
        return "unsupported";
    case State::kFailed:
        return "failed";
    case State::kDetached:
        return "detached";
    case State::kUnused:
        return "not used";
    case State::kAbsent:
        return "absent";
    }
    return "unknown";
}

lib::StringView resource_kind_name(ResourceKind kind) {
    switch (kind) {
    case ResourceKind::kNone:
        return "none";
    case ResourceKind::kIoPorts:
        return "I/O";
    case ResourceKind::kMemory:
        return "memory";
    case ResourceKind::kIrq:
        return "IRQ";
    case ResourceKind::kMsiVector:
        return "vector";
    case ResourceKind::kBusRange:
        return "buses";
    }
    return "unknown";
}

lib::StringView interrupt_mode_name(InterruptMode mode) {
    switch (mode) {
    case InterruptMode::kNone:
        return "none";
    case InterruptMode::kIrq:
        return "IRQ";
    case InterruptMode::kIntx:
        return "INTx";
    case InterruptMode::kMsi:
        return "MSI";
    case InterruptMode::kMsiX:
        return "MSI-X";
    case InterruptMode::kPolled:
        return "polled";
    }
    return "unknown";
}

lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kNotFound:
        return "no such device";
    case Status::kFull:
        return "the device registry is full";
    case Status::kNotBound:
        return "the device has no driver";
    case Status::kAlreadyBound:
        return "the device has a driver already";
    case Status::kNoDriver:
        return "no driver matches the device";
    case Status::kNotSupported:
        return "not supported for this device";
    case Status::kDriverError:
        return "the driver refused";
    }
    return "unknown status";
}

void add_resource(DeviceInfo& info, ResourceKind kind, uint64_t start, uint64_t size) {
    if (info.m_resource_count >= kMaxResources) {
        return;
    }
    info.m_resources[info.m_resource_count++] = Resource{kind, start, size};
}

DeviceId add_record(const DeviceInfo& info, int32_t pci_index) {
    VALK_ASSERT(!irq::in_interrupt(), "dev: a record added in interrupt context");
    const arch::InterruptGuard guard;
    if (used == kMaxDevices) {
        return kNoDevice;
    }
    Record& r = records[used];
    r.m_info = info;
    r.m_info.m_id = static_cast<DeviceId>(used + 1);
    r.m_pci = pci_index;
    r.m_driver = nullptr;
    ++used;
    return r.m_info.m_id;
}

Record* record(DeviceId id) {
    if (id == kNoDevice || id > used) {
        return nullptr;
    }
    return &records[id - 1];
}

size_t record_count() {
    return used;
}

Record& record_at(size_t index) {
    VALK_ASSERT(index < used, "dev: no such record");
    return records[index];
}

DeviceId platform_node() {
    return the_platform;
}

DeviceId acpi_node() {
    return the_acpi;
}

DeviceId pci_node() {
    return the_pci;
}

void lock() {
    const arch::InterruptGuard guard;
    while (held) {
        sched::wait(lock_waiters);
    }
    held = true;
}

void unlock() {
    const arch::InterruptGuard guard;
    VALK_ASSERT(held, "dev: unlock() without lock()");
    held = false;
    sched::wake_all(lock_waiters);
}

void init() {
    VALK_ASSERT(!initialized, "dev: init() called twice");
    initialized = true;
    const DeviceId root = add_node("system", "VALKRYIE machine", Bus::kRoot, kNoDevice);
    VALK_ASSERT(root == kRootDevice, "dev: the root is not record 1");
    the_platform = add_node("platform", "Legacy devices at fixed ports", Bus::kPlatform, root);
    the_acpi = add_node("acpi", "ACPI firmware tables", Bus::kAcpi, root);
    the_pci = add_node("pci", "PCI host", Bus::kPci, root);
}

Status add_platform(const PlatformDevice& device, DeviceId& id) {
    DeviceInfo info;
    info.m_parent = device.m_parent != kNoDevice ? device.m_parent : the_platform;
    info.m_bus = Bus::kPlatform;
    info.m_class = device.m_class;
    info.m_state = device.m_state;
    copy_text(device.m_name, info.m_name);
    copy_text(device.m_description, info.m_description);
    copy_text(device.m_driver, info.m_driver);
    copy_text(device.m_status, info.m_status);
    info.m_interrupt_mode = device.m_interrupt_mode;
    info.m_irq = device.m_irq;
    if (device.m_irq < 16) {
        info.m_vector = static_cast<uint8_t>(32 + device.m_irq);
    }
    for (const Resource& r : device.m_resources) {
        add_resource(info, r.m_kind, r.m_start, r.m_size);
    }
    id = add_record(info);
    return id == kNoDevice ? Status::kFull : Status::kOk;
}

Status set_state(DeviceId id, State state, lib::StringView status, lib::StringView driver) {
    Record* const r = record(id);
    if (r == nullptr) {
        return Status::kNotFound;
    }
    const arch::InterruptGuard guard;
    r->m_info.m_state = state;
    copy_text(status, r->m_info.m_status);
    if (!driver.empty()) {
        copy_text(driver, r->m_info.m_driver);
    }
    return Status::kOk;
}

Status set_interrupt(DeviceId id, InterruptMode mode, uint8_t irq) {
    Record* const r = record(id);
    if (r == nullptr) {
        return Status::kNotFound;
    }
    const arch::InterruptGuard guard;
    r->m_info.m_interrupt_mode = mode;
    r->m_info.m_irq = irq;
    r->m_info.m_vector = irq < 16 ? static_cast<uint8_t>(32 + irq) : 0;
    return Status::kOk;
}

size_t count() {
    return used;
}

bool info(size_t index, DeviceInfo& out) {
    const arch::InterruptGuard guard;
    if (index >= used) {
        return false;
    }
    out = records[index].m_info;
    refresh(records[index], out);
    return true;
}

bool find(DeviceId id, DeviceInfo& out) {
    return id != kNoDevice && info(id - 1, out);
}

Stats stats() {
    const arch::InterruptGuard guard;
    Stats s;
    s.m_devices = used;
    for (size_t i = 0; i < used; ++i) {
        const Record& r = records[i];
        switch (r.m_info.m_state) {
        case State::kBound:
            ++s.m_bound;
            break;
        case State::kNoDriver:
            ++s.m_no_driver;
            break;
        case State::kFailed:
        case State::kUnsupported:
            ++s.m_failed;
            break;
        case State::kDetached:
        case State::kUnused:
        case State::kAbsent:
            break;
        }
        s.m_pci_functions += r.m_pci >= 0 ? 1 : 0;
    }
    s.m_drivers = driver_count();
    return s;
}

bool driver_info(size_t index, lib::StringView& name, lib::StringView& description) {
    if (index >= driver_count()) {
        return false;
    }
    const drivers::Driver& d = driver_at(index);
    name = d.name();
    description = d.description();
    return true;
}

}  // namespace valk::dev
