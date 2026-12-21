#pragma once

// Message-signalled interrupts (ROADMAP 10.4, ARCHITECTURE.md §5): the vectors
// a PCI function's MSI or MSI-X messages raise at the local APIC, their
// allocation and their dispatch.
//
//   uint8_t vector = 0;
//   if (msi::allocate(&on_interrupt, &device, "edu0", vector) == msi::Status::kOk) {
//       const msi::Message message = msi::message(vector);   // what the function writes
//       ...program the function's MSI capability with it (pci/interrupts.hpp)...
//   }
//
// Vectors kFirstVector-kLastVector are MSI's: above the PICs' 32-47 and below
// the system call's 0x80, so a higher priority class than any PIC line. A
// handler runs like an IRQ handler (irq.hpp): interrupts off, short, no
// allocation, no blocking, no log; the dispatcher signals the end of
// interrupt to the local APIC before it calls it. Needs the local APIC
// (apic::ready()); without it every allocation is kUnavailable.

#include <stddef.h>
#include <stdint.h>

#include "interrupts/interrupt_frame.hpp"
#include "interrupts/vectors.hpp"
#include "lib/string_view.hpp"

namespace valk::msi {

inline constexpr uint8_t kFirstVector = 0x40;
inline constexpr uint8_t kLastVector = 0x7F;
inline constexpr size_t kVectorCount = kLastVector - kFirstVector + 1;

static_assert(kFirstVector >= intr::kIrqVectorBase + intr::kIrqCount,
              "MSI vectors overlap the PICs' IRQs");
static_assert(kLastVector < intr::kSystemCall, "MSI vectors reach the system-call gate");

[[nodiscard]] constexpr bool is_msi_vector(uint64_t vector) {
    return vector >= kFirstVector && vector <= kLastVector;
}

// The message a function writes to raise `vector` on the local APIC with ID
// `apic_id` (Intel SDM Vol. 3, 11.11): address 0xFEE00000 with the destination
// ID in bits 12-19, physical destination mode, no redirection hint; data the
// vector, fixed delivery, edge triggered.
struct Message {
    uint64_t m_address = 0;
    uint32_t m_data = 0;
};

inline constexpr uint64_t kMessageAddressBase = 0xFEE0'0000u;

[[nodiscard]] constexpr Message compose(uint32_t apic_id, uint8_t vector) {
    return Message{kMessageAddressBase | (uint64_t{apic_id & 0xFFu} << 12), vector};
}

static_assert(compose(0, 0x40).m_address == 0xFEE0'0000u && compose(0, 0x40).m_data == 0x40);
static_assert(compose(3, 0x41).m_address == 0xFEE0'3000u);

using Handler = void (*)(void* context);

enum class Status : uint8_t {
    kOk,
    kUnavailable,     // no local APIC is on
    kNoVector,        // all kVectorCount vectors are taken
    kInvalidHandler,  // a null handler
    kNotAllocated,    // a vector that is not MSI's or not allocated
};

[[nodiscard]] lib::StringView status_name(Status status);

// Whether MSI can be delivered: the local APIC is on.
[[nodiscard]] bool available();

// A free vector for `handler`, called with `context`; `owner` names it (at most
// 15 characters are kept). Normal kernel code, not interrupt context.
[[nodiscard]] Status allocate(Handler handler, void* context, lib::StringView owner,
                              uint8_t& vector);

// Frees `vector`. The function must no longer send it: an MSI that arrives
// after this is counted as unclaimed and acknowledged. Normal kernel code.
[[nodiscard]] Status release(uint8_t vector);

// The message for `vector` on the bootstrap processor. Precondition: available().
[[nodiscard]] Message message(uint8_t vector);

struct VectorInfo {
    uint8_t m_vector = 0;
    char m_owner[16] = {};
    uint64_t m_count = 0;  // interrupts delivered to its handler
};

struct Stats {
    size_t m_allocated = 0;     // vectors in use now
    uint64_t m_delivered = 0;   // interrupts given to handlers since boot
    uint64_t m_unclaimed = 0;   // MSI vectors that arrived with no handler
};

[[nodiscard]] Stats stats();

// The `index`th vector in use, in vector order. False past the last.
[[nodiscard]] bool vector_info(size_t index, VectorInfo& out);

// The interrupt dispatcher's entry for an MSI vector: false, doing nothing,
// without a local APIC (the vector is then unexpected). Precondition:
// is_msi_vector(frame.m_vector).
[[nodiscard]] bool dispatch(const intr::InterruptFrame& frame);

}  // namespace valk::msi
