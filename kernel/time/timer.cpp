#include "time/timer.hpp"

#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "drivers/pit.hpp"
#include "interrupts/irq.hpp"

namespace valk::timer {

namespace {

namespace pit = drivers::pit;

constinit uint64_t tick_count = 0;  // written by on_tick() only
constinit uint32_t pit_divisor = 0;
constinit bool initialized = false;
constinit TickHandler tick_handler = nullptr;

// IRQ0. The PIC has been acknowledged already (irq::dispatch()), so the tick
// handler may switch threads and return much later.
void on_tick(void* /*context*/) {
    __atomic_store_n(&tick_count, tick_count + 1, __ATOMIC_RELAXED);
    if (tick_handler != nullptr) {
        tick_handler();
    }
}

}  // namespace

void init() {
    VALK_ASSERT(!initialized, "timer: init() called twice");
    VALK_ASSERT(irq::ready(), "timer: init() before irq::init()");
    VALK_ASSERT(!arch::interrupts_enabled(), "timer: init() with interrupts on");

    pit_divisor = pit::divisor_for(kTickHz);
    pit::start_periodic(pit_divisor);
    const irq::Status registered = irq::register_handler(irq::kTimer, &on_tick);
    VALK_ASSERT(registered == irq::Status::kOk, "timer: the IRQ0 line is taken");
    const irq::Status unmasked = irq::unmask(irq::kTimer);
    VALK_ASSERT(unmasked == irq::Status::kOk, "timer: cannot unmask IRQ0");
    initialized = true;
}

bool ready() {
    return initialized;
}

uint64_t ticks() {
    return __atomic_load_n(&tick_count, __ATOMIC_RELAXED);
}

// ticks * divisor input cycles, at kInputFrequencyHz. The product overflows
// after about 490 years of uptime.
uint64_t uptime_ms() {
    return ticks_to_ms(ticks());
}

uint64_t ticks_to_ms(uint64_t count) {
    if (!initialized) {
        return 0;
    }
    return count * pit_divisor * 1000 / pit::kInputFrequencyHz;
}

uint32_t divisor() {
    return pit_divisor;
}

uint64_t frequency_millihz() {
    return initialized ? pit::frequency_millihz(pit_divisor) : 0;
}

void set_tick_handler(TickHandler handler) {
    const arch::InterruptGuard guard;
    tick_handler = handler;
}

uint64_t ticks_for_ms(uint64_t ms) {
    VALK_ASSERT(initialized, "timer: ticks_for_ms() before init()");
    // A tick lasts divisor / kInputFrequencyHz seconds.
    const uint64_t cycles = ms * pit::kInputFrequencyHz;
    const uint64_t per_tick_ms = uint64_t{pit_divisor} * 1000;
    return (cycles + per_tick_ms - 1) / per_tick_ms;
}

void sleep_ms(uint64_t ms) {
    VALK_ASSERT(initialized, "timer: sleep_ms() before init()");
    VALK_ASSERT(arch::interrupts_enabled(), "timer: sleep_ms() with interrupts off never wakes");
    VALK_ASSERT(!irq::in_interrupt(), "timer: sleep_ms() in an interrupt handler");
    // Plus one tick: the current one has partly elapsed already.
    const uint64_t deadline = ticks() + ticks_for_ms(ms) + 1;
    while (ticks() < deadline) {
        arch::halt();  // the next tick, or any other interrupt, ends it
    }
}

}  // namespace valk::timer
