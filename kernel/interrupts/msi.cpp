// MSI vectors: allocation and dispatch (ROADMAP 10.4, include/interrupts/msi.hpp).

#include "interrupts/msi.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "interrupts/apic.hpp"
#include "interrupts/irq.hpp"

namespace valk::msi {

namespace {

struct Slot {
    Handler m_handler = nullptr;
    void* m_context = nullptr;
    char m_owner[16] = {};
    uint64_t m_count = 0;
};

// Indexed by vector - kFirstVector. Changed only in normal code with
// interrupts off; the dispatcher reads it with interrupts off. One CPU.
constinit Slot slots[kVectorCount] = {};
constinit uint64_t delivered = 0;
constinit uint64_t unclaimed = 0;

}  // namespace

lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kUnavailable:
        return "no local APIC to deliver MSI";
    case Status::kNoVector:
        return "no free MSI vector";
    case Status::kInvalidHandler:
        return "null handler";
    case Status::kNotAllocated:
        return "vector not allocated";
    }
    return "unknown status";
}

bool available() {
    return apic::ready();
}

Status allocate(Handler handler, void* context, lib::StringView owner, uint8_t& vector) {
    VALK_ASSERT(!irq::in_interrupt(), "msi: allocate() in interrupt context");
    if (!available()) {
        return Status::kUnavailable;
    }
    if (handler == nullptr) {
        return Status::kInvalidHandler;
    }
    const arch::InterruptGuard guard;
    for (size_t i = 0; i < kVectorCount; ++i) {
        Slot& slot = slots[i];
        if (slot.m_handler != nullptr) {
            continue;
        }
        slot = Slot{};
        slot.m_handler = handler;
        slot.m_context = context;
        const size_t length = owner.size() < sizeof(slot.m_owner) - 1 ? owner.size()
                                                                     : sizeof(slot.m_owner) - 1;
        for (size_t c = 0; c < length; ++c) {
            slot.m_owner[c] = owner[c];
        }
        vector = static_cast<uint8_t>(kFirstVector + i);
        return Status::kOk;
    }
    return Status::kNoVector;
}

Status release(uint8_t vector) {
    VALK_ASSERT(!irq::in_interrupt(), "msi: release() in interrupt context");
    if (!is_msi_vector(vector)) {
        return Status::kNotAllocated;
    }
    const arch::InterruptGuard guard;
    Slot& slot = slots[vector - kFirstVector];
    if (slot.m_handler == nullptr) {
        return Status::kNotAllocated;
    }
    slot = Slot{};
    return Status::kOk;
}

Message message(uint8_t vector) {
    VALK_ASSERT(available(), "msi: message() without a local APIC");
    return compose(apic::info().m_id, vector);
}

Stats stats() {
    const arch::InterruptGuard guard;
    Stats out;
    for (const Slot& slot : slots) {
        out.m_allocated += slot.m_handler != nullptr ? 1 : 0;
    }
    out.m_delivered = delivered;
    out.m_unclaimed = unclaimed;
    return out;
}

bool vector_info(size_t index, VectorInfo& out) {
    const arch::InterruptGuard guard;
    size_t seen = 0;
    for (size_t i = 0; i < kVectorCount; ++i) {
        const Slot& slot = slots[i];
        if (slot.m_handler == nullptr) {
            continue;
        }
        if (seen++ == index) {
            out = VectorInfo{};
            out.m_vector = static_cast<uint8_t>(kFirstVector + i);
            for (size_t c = 0; c < sizeof(out.m_owner); ++c) {
                out.m_owner[c] = slot.m_owner[c];
            }
            out.m_count = slot.m_count;
            return true;
        }
    }
    return false;
}

bool dispatch(const intr::InterruptFrame& frame) {
    if (!apic::ready()) {
        return false;
    }
    Slot& slot = slots[frame.m_vector - kFirstVector];
    // The end of interrupt first, as for the PICs (irq::dispatch()): the
    // interrupt gate keeps interrupts off until iretq anyway.
    apic::end_of_interrupt();
    if (slot.m_handler == nullptr) {
        ++unclaimed;
        return true;
    }
    ++slot.m_count;
    ++delivered;
    // Counted as an IRQ handler, so that code that must not run in interrupt
    // context sees that it does (irq::in_interrupt()).
    const uint32_t depth = irq::nesting();
    irq::set_nesting(depth + 1);
    slot.m_handler(slot.m_context);
    irq::set_nesting(depth);
    return true;
}

}  // namespace valk::msi
