// Interrupts of PCI functions: MSI-X, MSI and shared INTx (ROADMAP 10.4,
// include/pci/interrupts.hpp). Capability layouts: PCI Local Bus 3.0, 6.8.

#include "pci/interrupts.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "arch/x86/mmio.hpp"
#include "core/assert.hpp"
#include "interrupts/irq.hpp"
#include "interrupts/msi.hpp"
#include "interrupts/vectors.hpp"
#include "memory/mmio.hpp"
#include "pci/config.hpp"
#include "pci/pci.hpp"

namespace valk::pci {

namespace {

struct State {
    InterruptRoute m_route;
    InterruptHandler m_handler = nullptr;
    void* m_context = nullptr;
    uint64_t m_count = 0;
    Address m_address;
    arch::MmioWindow m_msix_table;  // MSI-X: the function's table
};

// One per function table entry. Changed in normal code only, with the
// interrupt not live yet or no longer live; the entry functions below read it.
constinit State states[kMaxFunctions] = {};
constinit bool messages_allowed = true;

void set_command_bits(Address address, uint16_t set, uint16_t clear) {
    const uint16_t command = read16(address, kCommand);
    write16(address, kCommand, static_cast<uint16_t>((command | set) & ~clear));
}

// The handlers the vector or the line calls: count, then the driver's.
void message_entry(void* context) {
    State& state = *static_cast<State*>(context);
    ++state.m_count;
    state.m_handler(state.m_context);
}

void intx_entry(void* context) {
    State& state = *static_cast<State*>(context);
    // On a shared line, only a function that is asserting INTx is called.
    if ((read16(state.m_address, kStatus) & kStatusInterrupt) == 0) {
        return;
    }
    ++state.m_count;
    state.m_handler(state.m_context);
}

// The memory BAR window that holds `bytes` at `offset` of BAR `bir`.
[[nodiscard]] bool map_bar_range(const Function& f, uint8_t bir, uint32_t offset, size_t bytes,
                                 arch::MmioWindow& out) {
    if (bir >= f.m_bar_count) {
        return false;
    }
    const Bar& bar = f.m_bars[bir];
    if (bar.m_kind != BarKind::kMemory32 && bar.m_kind != BarKind::kMemory64) {
        return false;
    }
    if (bar.m_base == 0 || offset > bar.m_size || bytes > bar.m_size - offset) {
        return false;
    }
    // The direct map below 4 GiB, an uncached mapping above (ROADMAP 11.1).
    mm::VirtAddr virt;
    if (!mm::map_mmio(mm::PhysAddr{bar.m_base + offset}, bytes, virt)) {
        return false;
    }
    out = arch::MmioWindow{virt.as_ptr<volatile uint8_t>(), bytes};
    return true;
}

[[nodiscard]] bool enable_msix(const Function& f, State& state, uint8_t vector) {
    const auto cap = static_cast<uint16_t>(f.m_msix);
    const uint16_t control = read16(f.m_address, static_cast<uint16_t>(cap + kMsiXControl));
    const uint32_t table = read32(f.m_address, static_cast<uint16_t>(cap + kMsiXTable));
    const size_t entries = msix_table_size(control);
    if (!map_bar_range(f, static_cast<uint8_t>(table & kMsiXBirMask), table & ~kMsiXBirMask,
                       entries * kMsiXEntrySize, state.m_msix_table)) {
        return false;
    }
    // Enabled with the whole function masked while entry 0 is written; the
    // other entries keep their reset state, masked.
    write16(f.m_address, static_cast<uint16_t>(cap + kMsiXControl),
            static_cast<uint16_t>(control | kMsiXEnable | kMsiXFunctionMask));
    const msi::Message message = msi::message(vector);
    const arch::MmioWindow& t = state.m_msix_table;
    t.write32(kMsiXEntryControl, kMsiXEntryMasked);
    t.write32(kMsiXEntryAddressLow, static_cast<uint32_t>(message.m_address));
    t.write32(kMsiXEntryAddressHigh, static_cast<uint32_t>(message.m_address >> 32));
    t.write32(kMsiXEntryData, message.m_data);
    t.write32(kMsiXEntryControl, 0);
    set_command_bits(f.m_address, kCommandBusMaster | kCommandInterruptDisable, 0);
    write16(f.m_address, static_cast<uint16_t>(cap + kMsiXControl),
            static_cast<uint16_t>((control | kMsiXEnable) & ~kMsiXFunctionMask));
    return true;
}

void enable_msi(const Function& f, uint8_t vector) {
    const auto cap = static_cast<uint16_t>(f.m_msi);
    const auto control_at = static_cast<uint16_t>(cap + kMsiControl);
    const uint16_t control = read16(f.m_address, control_at);
    // Off while the message is written; one vector (multiple-message enable 0).
    write16(f.m_address, control_at,
            static_cast<uint16_t>(control & ~(kMsiEnable | kMsiMultipleEnableMask)));
    const msi::Message message = msi::message(vector);
    write32(f.m_address, static_cast<uint16_t>(cap + kMsiAddressLow),
            static_cast<uint32_t>(message.m_address));
    if ((control & kMsi64Bit) != 0) {
        write32(f.m_address, static_cast<uint16_t>(cap + kMsiAddressHigh),
                static_cast<uint32_t>(message.m_address >> 32));
    }
    const auto data_at = static_cast<uint16_t>(cap + msi_data_offset(control));
    write16(f.m_address, data_at, static_cast<uint16_t>(message.m_data));
    if ((control & kMsiPerVectorMasking) != 0) {
        write32(f.m_address, static_cast<uint16_t>(data_at + 4), 0);  // vector 0 unmasked
    }
    set_command_bits(f.m_address, kCommandBusMaster | kCommandInterruptDisable, 0);
    write16(f.m_address, control_at,
            static_cast<uint16_t>((control & ~kMsiMultipleEnableMask) | kMsiEnable));
}

// MSI or MSI-X with a fresh vector. False, with nothing changed, if it fails.
[[nodiscard]] bool try_message(const Function& f, State& state, InterruptMode mode,
                               lib::StringView owner) {
    uint8_t vector = 0;
    if (msi::allocate(&message_entry, &state, owner, vector) != msi::Status::kOk) {
        return false;
    }
    if (mode == InterruptMode::kMsiX) {
        if (!enable_msix(f, state, vector)) {
            static_cast<void>(msi::release(vector));
            return false;
        }
    } else {
        enable_msi(f, vector);
    }
    state.m_route = InterruptRoute{mode, f.m_interrupt_pin, kInterruptLineUnknown, vector};
    return true;
}

[[nodiscard]] InterruptStatus try_intx(const Function& f, State& state) {
    const InterruptRoute route = legacy_route(f);
    if (route.m_mode != InterruptMode::kIntx) {
        return InterruptStatus::kNoRoute;
    }
    if (irq::register_shared_handler(route.m_irq, &intx_entry, &state) != irq::Status::kOk) {
        return InterruptStatus::kLineUnavailable;
    }
    set_command_bits(f.m_address, 0, kCommandInterruptDisable);
    const irq::Status unmasked = irq::unmask(route.m_irq);
    VALK_ASSERT(unmasked == irq::Status::kOk, "pci: cannot unmask a shared INTx line");
    state.m_route = route;
    return InterruptStatus::kOk;
}

}  // namespace

lib::StringView interrupt_mode_name(InterruptMode mode) {
    switch (mode) {
    case InterruptMode::kNone:
        return "none";
    case InterruptMode::kIntx:
        return "INTx";
    case InterruptMode::kMsi:
        return "MSI";
    case InterruptMode::kMsiX:
        return "MSI-X";
    }
    return "unknown";
}

lib::StringView interrupt_status_name(InterruptStatus status) {
    switch (status) {
    case InterruptStatus::kOk:
        return "ok";
    case InterruptStatus::kNoSuchFunction:
        return "no such PCI function";
    case InterruptStatus::kInvalidHandler:
        return "null handler";
    case InterruptStatus::kBusy:
        return "the function has an interrupt already";
    case InterruptStatus::kNoRoute:
        return "no MSI, no MSI-X and no routed INTx";
    case InterruptStatus::kLineUnavailable:
        return "its INTx line is not available";
    }
    return "unknown status";
}

InterruptRoute legacy_route(const Function& function) {
    if (function.m_interrupt_pin == kInterruptPinNone ||
        function.m_interrupt_line >= intr::kIrqCount || function.m_interrupt_line == 2) {
        return InterruptRoute{};
    }
    return InterruptRoute{InterruptMode::kIntx, function.m_interrupt_pin, function.m_interrupt_line,
                          static_cast<uint8_t>(intr::irq_to_vector(function.m_interrupt_line))};
}

InterruptStatus request_interrupt(size_t index, InterruptHandler handler, void* context,
                                  lib::StringView owner, InterruptMode best,
                                  InterruptRoute& out) {
    VALK_ASSERT(!irq::in_interrupt(), "pci: request_interrupt() in interrupt context");
    if (index >= function_count()) {
        return InterruptStatus::kNoSuchFunction;
    }
    if (handler == nullptr) {
        return InterruptStatus::kInvalidHandler;
    }
    State& state = states[index];
    if (state.m_route.m_mode != InterruptMode::kNone) {
        return InterruptStatus::kBusy;
    }
    const Function& f = function(index);
    state = State{};
    state.m_handler = handler;
    state.m_context = context;
    state.m_address = f.m_address;

    InterruptStatus status = InterruptStatus::kNoRoute;
    if (!messages_allowed && best != InterruptMode::kNone) {
        best = InterruptMode::kIntx;  // "nomsi"
    }
    if (best == InterruptMode::kMsiX && f.m_msix != 0 &&
        try_message(f, state, InterruptMode::kMsiX, owner)) {
        status = InterruptStatus::kOk;
    } else if ((best == InterruptMode::kMsiX || best == InterruptMode::kMsi) && f.m_msi != 0 &&
               try_message(f, state, InterruptMode::kMsi, owner)) {
        status = InterruptStatus::kOk;
    } else if (best != InterruptMode::kNone) {
        status = try_intx(f, state);
    }
    if (status != InterruptStatus::kOk) {
        state = State{};
        return status;
    }
    out = state.m_route;
    return InterruptStatus::kOk;
}

void release_interrupt(size_t index) {
    VALK_ASSERT(!irq::in_interrupt(), "pci: release_interrupt() in interrupt context");
    if (index >= function_count()) {
        return;
    }
    State& state = states[index];
    const Function& f = function(index);
    switch (state.m_route.m_mode) {
    case InterruptMode::kNone:
        return;
    case InterruptMode::kMsiX: {
        state.m_msix_table.write32(kMsiXEntryControl, kMsiXEntryMasked);
        const auto at = static_cast<uint16_t>(f.m_msix + kMsiXControl);
        write16(f.m_address, at, static_cast<uint16_t>(read16(f.m_address, at) & ~kMsiXEnable));
        static_cast<void>(msi::release(state.m_route.m_vector));
        break;
    }
    case InterruptMode::kMsi: {
        const auto at = static_cast<uint16_t>(f.m_msi + kMsiControl);
        write16(f.m_address, at, static_cast<uint16_t>(read16(f.m_address, at) & ~kMsiEnable));
        static_cast<void>(msi::release(state.m_route.m_vector));
        break;
    }
    case InterruptMode::kIntx:
        set_command_bits(f.m_address, kCommandInterruptDisable, 0);
        static_cast<void>(
            irq::unregister_shared_handler(state.m_route.m_irq, &intx_entry, &state));
        break;
    }
    const arch::InterruptGuard guard;
    state = State{};
}

void set_message_interrupts_allowed(bool allowed) {
    messages_allowed = allowed;
}

bool message_interrupts_allowed() {
    return messages_allowed;
}

InterruptUse interrupt_use(size_t index) {
    if (index >= function_count()) {
        return InterruptUse{};
    }
    const arch::InterruptGuard guard;
    return InterruptUse{states[index].m_route, states[index].m_count};
}

}  // namespace valk::pci
