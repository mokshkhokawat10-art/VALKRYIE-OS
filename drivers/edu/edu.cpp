// The QEMU edu device driver (ROADMAP 10.7, include/drivers/edu.hpp).

#include "drivers/edu.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "arch/x86/mmio.hpp"
#include "drivers/driver.hpp"
#include "lib/fixed_string.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::drivers::edu {

namespace {

constexpr size_t kRegIdentification = 0x00;
constexpr size_t kRegLiveness = 0x04;
constexpr size_t kRegFactorial = 0x08;
constexpr size_t kRegStatus = 0x20;
constexpr size_t kRegInterruptStatus = 0x24;
constexpr size_t kRegInterruptRaise = 0x60;
constexpr size_t kRegInterruptAck = 0x64;
constexpr size_t kRegDmaSource = 0x80;
constexpr size_t kRegDmaDestination = 0x88;
constexpr size_t kRegDmaCount = 0x90;
constexpr size_t kRegDmaCommand = 0x98;
constexpr size_t kRegisterBytes = 0x100;  // all the driver touches of the 1 MiB BAR

constexpr uint32_t kIdentificationMagic = 0xED;
constexpr uint32_t kStatusComputing = 1u << 0;
constexpr uint32_t kStatusInterruptOnFactorial = 1u << 7;
constexpr uint32_t kInterruptFactorial = 0x0000'0001u;
constexpr uint32_t kInterruptDma = 0x0000'0100u;
constexpr uint32_t kInterruptTest = 0x0001'0000u;  // any bit: raised by the driver itself
constexpr uint64_t kDmaRun = 1u << 0;
constexpr uint64_t kDmaToRam = 1u << 1;
constexpr uint64_t kDmaInterrupt = 1u << 2;
constexpr uint64_t kDeviceBuffer = 0x40000;
constexpr uint64_t kDmaLimit = uint64_t{1} << 28;  // the device's DMA mask
constexpr size_t kDmaTestBytes = 256;

constexpr uint32_t kFactorialInput = 10;
constexpr uint32_t kFactorialResult = 3'628'800;
// One timer tick: sleep_ms() never sleeps less than asked, so the waits below
// last at least their limit.
constexpr uint32_t kWaitStepMs = 10;
constexpr uint32_t kInterruptWaitMs = 500;
constexpr uint32_t kDmaWaitMs = 2000;  // the device completes DMA after 100 ms of virtual time

constexpr PciMatch kMatches[] = {{kVendor, kDevice}};

struct Instance {
    PciDevice* m_device = nullptr;
    arch::MmioWindow m_registers;
    InterruptKind m_interrupt = InterruptKind::kNone;
    DmaBuffer m_dma;
    // What the interrupt handler saw, and how often: shared with start(), so
    // every access is an atomic builtin (one CPU: atomic against the handler).
    uint32_t m_seen = 0;
    uint64_t m_interrupts = 0;
};

constexpr size_t kMaxInstances = 2;

// Called with the device's interrupt: acknowledge what it raised and record it.
void on_interrupt(void* context) {
    Instance& in = *static_cast<Instance*>(context);
    const uint32_t raised = in.m_registers.read32(kRegInterruptStatus);
    if (raised == 0) {
        return;  // not this device (a shared INTx line)
    }
    in.m_registers.write32(kRegInterruptAck, raised);
    __atomic_fetch_or(&in.m_seen, raised, __ATOMIC_RELAXED);
    __atomic_fetch_add(&in.m_interrupts, 1, __ATOMIC_RELAXED);
}

class EduDriver final : public Driver {
public:
    constexpr EduDriver()
        : Driver("edu", "QEMU edu device: MMIO, MSI, DMA", DeviceClass::kOther,
                 lib::Span<const PciMatch>{kMatches}) {}

    Status attach(PciDevice& device) override {
        Instance* in = free_instance();
        if (in == nullptr) {
            return Status::kNoResources;
        }
        BarMapping bar;
        if (const Status status = device.map_bar(0, bar); status != Status::kOk) {
            return status;
        }
        if (bar.m_type != BarType::kMemory || bar.m_size < kRegisterBytes) {
            return Status::kNotSupported;
        }
        in->m_registers = arch::MmioWindow{bar.m_mmio};
        const uint32_t id = in->m_registers.read32(kRegIdentification);
        if ((id & 0xFF) != kIdentificationMagic) {
            return Status::kNotSupported;
        }
        // Liveness: the register returns the inverse of what was written.
        constexpr uint32_t kProbe = 0x1234'5678u;
        in->m_registers.write32(kRegLiveness, kProbe);
        if (in->m_registers.read32(kRegLiveness) != ~kProbe) {
            return Status::kDeviceError;
        }
        // Nothing stale before the interrupt goes live.
        in->m_registers.write32(kRegInterruptAck, 0xFFFF'FFFFu);
        in->m_seen = 0;
        in->m_interrupts = 0;
        if (device.request_interrupt(&on_interrupt, in, InterruptKind::kMsiX, in->m_interrupt) !=
            Status::kOk) {
            return Status::kNoInterrupt;
        }
        // One page: the first half goes out to the device, the second comes back.
        if (device.allocate_dma(2 * kDmaTestBytes, in->m_dma) != Status::kOk) {
            in->m_dma = DmaBuffer{};
        }
        device.set_bus_master(true);
        in->m_device = &device;

        lib::FixedString<64> text;
        text.format("edu %u.%u, %s vector 0x%02X; self-test pending", id >> 24, (id >> 16) & 0xFF,
                    interrupt_kind_name(in->m_interrupt), device.interrupt_vector());
        device.set_status(text.view());
        return Status::kOk;
    }

    [[nodiscard]] bool has_start() const override { return true; }

    Status start(PciDevice& device) override {
        Instance* in = instance_of(device);
        if (in == nullptr) {
            return Status::kNotSupported;
        }
        lib::FixedString<64> text;
        // 1. An interrupt the driver raises itself.
        if (!raise_and_wait(device, *in, kInterruptTest, kInterruptWaitMs, [](Instance& i) {
                i.m_registers.write32(kRegInterruptRaise, kInterruptTest);
            })) {
            text.format("%s: test interrupt never arrived", interrupt_kind_name(in->m_interrupt));
            device.set_status(text.view());
            return Status::kTimeout;
        }
        // 2. The factorial unit, with its completion interrupt.
        if (!raise_and_wait(device, *in, kInterruptFactorial, kInterruptWaitMs, [](Instance& i) {
                i.m_registers.write32(kRegStatus, kStatusInterruptOnFactorial);
                i.m_registers.write32(kRegFactorial, kFactorialInput);
            })) {
            device.set_status("factorial: no completion interrupt");
            return Status::kTimeout;
        }
        const uint32_t factorial = in->m_registers.read32(kRegFactorial);
        if ((in->m_registers.read32(kRegStatus) & kStatusComputing) != 0 ||
            factorial != kFactorialResult) {
            text.format("factorial: %u! read as %u", kFactorialInput, factorial);
            device.set_status(text.view());
            return Status::kDeviceError;
        }
        // 3. DMA out to the device and back, each with its interrupt.
        const Status dma = dma_round_trip(device, *in);
        if (dma != Status::kOk && dma != Status::kNotSupported) {
            return dma;
        }
        // At most dev::kMaxStatusText (63) characters.
        text.format("%s 0x%02X; self-test passed: IRQ, %u!=%u, %s",
                    interrupt_kind_name(in->m_interrupt), device.interrupt_vector(),
                    kFactorialInput, factorial,
                    dma == Status::kOk ? lib::StringView{"DMA 256 B"} : lib::StringView{"no DMA"});
        device.set_status(text.view());
        return Status::kOk;
    }

    [[nodiscard]] bool can_detach() const override { return true; }

    Status detach(PciDevice& device) override {
        Instance* in = instance_of(device);
        if (in == nullptr) {
            return Status::kNotSupported;
        }
        device.release_interrupt();
        in->m_registers.write32(kRegStatus, 0);
        in->m_registers.write32(kRegInterruptAck, 0xFFFF'FFFFu);
        device.set_bus_master(false);
        if (!in->m_dma.m_bytes.empty()) {
            device.free_dma(in->m_dma);
        }
        *in = Instance{};
        device.set_status("detached: interrupt released, bus mastering off");
        return Status::kOk;
    }

private:
    [[nodiscard]] Instance* free_instance() {
        for (Instance& in : m_instances) {
            if (in.m_device == nullptr) {
                return &in;
            }
        }
        return nullptr;
    }

    [[nodiscard]] Instance* instance_of(const PciDevice& device) {
        for (Instance& in : m_instances) {
            if (in.m_device == &device) {
                return &in;
            }
        }
        return nullptr;
    }

    // Clears `bit` in what the handler saw, runs `trigger`, then waits up to
    // `limit_ms` for the handler to see it again.
    template <typename Trigger>
    [[nodiscard]] static bool raise_and_wait(PciDevice& device, Instance& in, uint32_t bit,
                                             uint32_t limit_ms, Trigger trigger) {
        __atomic_fetch_and(&in.m_seen, ~bit, __ATOMIC_RELAXED);
        trigger(in);
        for (uint32_t waited = 0; waited <= limit_ms; waited += kWaitStepMs) {
            if ((__atomic_load_n(&in.m_seen, __ATOMIC_ACQUIRE) & bit) != 0) {
                return true;
            }
            device.sleep_ms(kWaitStepMs);
        }
        return (__atomic_load_n(&in.m_seen, __ATOMIC_ACQUIRE) & bit) != 0;
    }

    [[nodiscard]] static Status dma_round_trip(PciDevice& device, Instance& in) {
        if (in.m_dma.m_bytes.size() < 2 * kDmaTestBytes ||
            in.m_dma.m_bus_address + 2 * kDmaTestBytes > kDmaLimit) {
            return Status::kNotSupported;  // no buffer the device can reach
        }
        const lib::Span<uint8_t> out = in.m_dma.m_bytes.subspan(0, kDmaTestBytes);
        const lib::Span<uint8_t> back = in.m_dma.m_bytes.subspan(kDmaTestBytes, kDmaTestBytes);
        for (size_t i = 0; i < kDmaTestBytes; ++i) {
            out[i] = static_cast<uint8_t>(i * 7 + 3);
            back[i] = 0;
        }
        const uint64_t out_address = in.m_dma.m_bus_address;
        const uint64_t back_address = in.m_dma.m_bus_address + kDmaTestBytes;
        const auto transfer = [&](uint64_t source, uint64_t destination, uint64_t direction) {
            return raise_and_wait(device, in, kInterruptDma, kDmaWaitMs, [&](Instance& i) {
                i.m_registers.write64(kRegDmaSource, source);
                i.m_registers.write64(kRegDmaDestination, destination);
                i.m_registers.write64(kRegDmaCount, kDmaTestBytes);
                i.m_registers.write64(kRegDmaCommand, kDmaRun | kDmaInterrupt | direction);
            });
        };
        if (!transfer(out_address, kDeviceBuffer, 0)) {
            device.set_status("DMA to the device: no completion interrupt");
            return Status::kTimeout;
        }
        if (!transfer(kDeviceBuffer, back_address, kDmaToRam)) {
            device.set_status("DMA from the device: no completion interrupt");
            return Status::kTimeout;
        }
        // The device wrote `back` behind the compiler's back: the waits above
        // were calls it cannot see into, so these loads are fresh.
        for (size_t i = 0; i < kDmaTestBytes; ++i) {
            if (back[i] != out[i]) {
                lib::FixedString<64> text;
                text.format("DMA: byte %u came back as 0x%02X, not 0x%02X", i, back[i], out[i]);
                device.set_status(text.view());
                return Status::kDeviceError;
            }
        }
        return Status::kOk;
    }

    Instance m_instances[kMaxInstances] = {};
};

constinit EduDriver the_driver;

}  // namespace

Driver& driver() {
    return the_driver;
}

}  // namespace valk::drivers::edu
