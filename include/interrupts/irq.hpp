#pragma once

// Hardware IRQs (ROADMAP 2.7, ARCHITECTURE.md §5): the 16 lines of the two
// 8259 PICs, remapped to vectors 32-47, one handler per line or, since
// ROADMAP 10.4, up to kMaxSharedHandlers shared ones.
//
//   irq::init();                                               kmain, once
//   if (irq::register_handler(irq::kKeyboard, on_key, &kbd) != irq::Status::kOk) ...
//   if (irq::unmask(irq::kKeyboard) != irq::Status::kOk) ...
//
// The dispatcher acknowledges each IRQ at the PIC itself, before it calls the
// handler, so a handler never sends an EOI. Handlers run with interrupts off,
// on the interrupted stack: they must be short, must not allocate, block or
// log, and pass their work on through a ring buffer (ARCHITECTURE.md §2).
// Every line starts masked. A line can be unmasked only while it has a handler,
// and unregistering a handler masks its line first.

#include <stddef.h>
#include <stdint.h>

#include "interrupts/vectors.hpp"
#include "lib/string_view.hpp"

namespace valk::irq {

// The ISA lines that the kernel names. IRQ n arrives at vector 32 + n.
inline constexpr uint8_t kTimer = 0;     // PIT 8254, channel 0 (ROADMAP 4.2)
inline constexpr uint8_t kKeyboard = 1;  // PS/2 port 1 (ROADMAP 3.1)
inline constexpr uint8_t kCascade = 2;   // the slave PIC: never registered or unmasked
inline constexpr uint8_t kCom2 = 3;
inline constexpr uint8_t kCom1 = 4;
inline constexpr uint8_t kRtc = 8;       // CMOS real-time clock
inline constexpr uint8_t kMouse = 12;    // PS/2 port 2 (ROADMAP 6.6)
inline constexpr uint8_t kPrimaryAta = 14;
inline constexpr uint8_t kSecondaryAta = 15;

// Called in interrupt context with the context pointer given at registration.
using Handler = void (*)(void* context);

enum class Status : uint8_t {
    kOk,
    kInvalidIrq,         // 16 or more
    kReservedIrq,        // kCascade
    kInvalidHandler,     // a null handler
    kAlreadyRegistered,  // the line has an exclusive handler, or this one already
    kNotRegistered,      // no handler, or another one than named
    // ROADMAP 10.4: shared lines.
    kLineShared,         // an exclusive handler for a line that has shared ones
    kTooManyHandlers,    // kMaxSharedHandlers shared handlers on the line already
};

// Shared lines (ROADMAP 10.4). PCI INTx lines and the ACPI SCI are
// level-triggered and may share one PIC input. A line has either one exclusive
// handler (register_handler()) or up to kMaxSharedHandlers shared ones
// (register_shared_handler()); on each IRQ of a shared line every shared
// handler runs, in registration order, and each checks whether its own device
// raised it. The PIC is acknowledged before them, as for an exclusive handler:
// a level-triggered line still asserted when the handlers return would raise
// the IRQ again, so each must clear its device's condition before it returns.
inline constexpr size_t kMaxSharedHandlers = 4;

[[nodiscard]] lib::StringView status_name(Status status);

// What one line has seen since boot: IRQs given to its handler, IRQs that found
// no handler (the line is then masked), and spurious IRQs (IRQ7 and IRQ15 only).
struct Stats {
    uint64_t m_handled;
    uint64_t m_unhandled;
    uint64_t m_spurious;
};

// Remaps the PICs to vectors 32-47 with every line masked. Call once, from
// kmain, after idt::init() and with interrupts off; interrupts stay off.
void init();

// True once init() has remapped the PICs.
[[nodiscard]] bool ready();

// Installs `handler` for `irq`; the line stays masked until unmask(). Not from
// interrupt context: the handler table changes only in normal kernel code, with
// interrupts off for the change.
[[nodiscard]] Status register_handler(uint8_t irq, Handler handler, void* context = nullptr);

// Masks `irq`, then removes `handler`, which must be the one installed. Not
// from interrupt context.
[[nodiscard]] Status unregister_handler(uint8_t irq, Handler handler);

// Adds a shared handler to `irq` (above); the line stays as it is, masked
// until unmask() if it was. Not from interrupt context.
[[nodiscard]] Status register_shared_handler(uint8_t irq, Handler handler, void* context);

// Removes the shared handler registered with `handler` and `context`. The last
// one to go masks the line first. Not from interrupt context.
[[nodiscard]] Status unregister_shared_handler(uint8_t irq, Handler handler, void* context);

// Who uses a line: an exclusive handler, or how many shared ones.
struct LineUse {
    bool m_exclusive = false;
    uint8_t m_shared = 0;
    bool m_masked = true;
};

// Precondition: irq < intr::kIrqCount.
[[nodiscard]] LineUse line_use(uint8_t irq);

// Opens or closes one line at the PIC. unmask() needs a registered handler
// (exclusive or shared).
// Both work in interrupt context too: a handler may mask its own line. Call
// after init().
[[nodiscard]] Status unmask(uint8_t irq);
[[nodiscard]] Status mask(uint8_t irq);

// True while an IRQ handler runs.
[[nodiscard]] bool in_interrupt();

// How many IRQ handlers are running, nested. For the scheduler only (ROADMAP
// 5.7): a thread switched away inside the timer handler resumes there later,
// while the thread switched to may resume in normal code, so the count is
// saved and restored per thread at each switch.
[[nodiscard]] uint32_t nesting();
void set_nesting(uint32_t depth);

// The line's counters. Precondition: irq < intr::kIrqCount.
[[nodiscard]] Stats stats(uint8_t irq);

}  // namespace valk::irq
