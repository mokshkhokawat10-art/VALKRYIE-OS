// The network stack's core (ROADMAP 12.1, include/net/net.hpp): the packet
// pool, the interfaces, Ethernet framing, the loopback interface, the "net"
// thread and the stack's information calls.

#include <stddef.h>
#include <stdint.h>

#include "core/assert.hpp"
#include "core/log.hpp"
#include "drivers/net_device.hpp"
#include "drivers/pit.hpp"
#include "lib/bytes.hpp"
#include "lib/fixed_string.hpp"
#include "lib/inet.hpp"
#include "lib/new.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "memory/heap.hpp"
#include "net/net.hpp"
#include "net/wire.hpp"
#include "net_internal.hpp"
#include "process/scheduler.hpp"
#include "time/timer.hpp"

namespace valk::net {

namespace internal {

constinit Interface interfaces[kMaxInterfaces] = {};
constinit Stats counters = {};
constinit Config boot_config = {};

}  // namespace internal

namespace {

using namespace internal;

constexpr uint64_t kTimerPeriodMs = 100;
constexpr uint64_t kIdleWaitMs = 100;
constexpr uint64_t kPolledWaitMs = 10;
constexpr size_t kMaxLoopbackQueue = 64;
constexpr size_t kFramesPerRound = 64;
constexpr size_t kMaxNotes = 8;
constexpr size_t kNoteLength = 120;

constinit bool initialized = false;
constinit Packet* pool = nullptr;
constinit Packet* free_list = nullptr;
constinit uint32_t free_count = 0;
constinit PacketQueue loopback_queue = {};
constinit sched::WaitQueue thread_waiters = {};
constinit volatile bool work_pending = false;
constinit uint64_t last_us = 0;
constinit char notes[kMaxNotes][kNoteLength + 1] = {};
constinit size_t note_count = 0;
constinit uint32_t notes_lost = 0;

void on_device_event(void*) {
    wake();
}

void copy_name(lib::StringView from, char* to, size_t capacity) {
    size_t n = 0;
    for (; n < from.size() && n + 1 < capacity; ++n) {
        to[n] = from[n];
    }
    to[n] = '\0';
}

void eth_input(Interface& iface, Packet* p) {
    if (p->m_size < wire::kEthernetHeader) {
        ++iface.m_rx_dropped;
        packet_free(p);
        return;
    }
    const uint8_t* frame = p->bytes();
    bool to_us = true;
    bool broadcast = true;
    for (size_t i = 0; i < wire::kMacBytes; ++i) {
        to_us = to_us && frame[wire::kEthDestination + i] == iface.m_mac[i];
        broadcast = broadcast && frame[wire::kEthDestination + i] == 0xFF;
    }
    if (!to_us && !broadcast) {
        ++iface.m_rx_dropped;  // multicast, or another station's
        packet_free(p);
        return;
    }
    const uint16_t type = wire::load16(frame + wire::kEthType);
    p->pull(wire::kEthernetHeader);
    switch (type) {
    case wire::kEtherTypeIpv4:
        ip_input(iface, p);
        return;
    case wire::kEtherTypeArp:
        arp_input(iface, p);
        return;
    default:
        ++iface.m_rx_dropped;
        packet_free(p);
        return;
    }
}

// Every frame waiting in every device, each in a round of its own with the
// lock, so that interrupts get in between.
bool poll_devices() {
    bool any_polled = false;
    for (size_t i = 1; i < kMaxInterfaces; ++i) {
        for (size_t n = 0; n < kFramesPerRound; ++n) {
            const Guard guard;
            Interface& iface = interfaces[i];
            if (!iface.m_used || !iface.m_present || iface.m_device == nullptr) {
                break;
            }
            any_polled = any_polled || !iface.m_device->interrupt_driven();
            Packet* p = packet_alloc();
            if (p == nullptr) {
                break;  // the device keeps them until buffers come back
            }
            size_t length = 0;
            if (!iface.m_device->receive(lib::Span<uint8_t>{p->m_data, kPacketBytes}, length)) {
                packet_free(p);
                break;
            }
            p->m_start = 0;
            p->m_size = length;
            ++iface.m_rx_packets;
            iface.m_rx_bytes += length;
            if (!iface.m_up) {
                ++iface.m_rx_dropped;
                packet_free(p);
                continue;
            }
            eth_input(iface, p);
        }
    }
    return any_polled;
}

void run_loopback() {
    for (size_t n = 0; n < kMaxLoopbackQueue; ++n) {
        const Guard guard;
        Packet* p = loopback_queue.pop();
        if (p == nullptr) {
            return;
        }
        Interface& lo = interfaces[kLoopback];
        ++lo.m_rx_packets;
        lo.m_rx_bytes += p->m_size;
        ip_input(lo, p);
    }
}

void check_links() {
    for (size_t i = 1; i < kMaxInterfaces; ++i) {
        const Guard guard;
        Interface& iface = interfaces[i];
        if (!iface.m_used || !iface.m_present || iface.m_device == nullptr) {
            continue;
        }
        const bool link = iface.m_device->link_up();
        if (link != iface.m_link) {
            iface.m_link = link;
            lib::FixedString<kNoteLength> text;
            text.format("net: %s: link %s", lib::StringView{iface.m_name},
                        link ? lib::StringView{"up"} : lib::StringView{"down"});
            note(text.view());
            if (link && iface.m_method == Method::kDhcp && iface.m_dhcp != DhcpState::kBound) {
                dhcp_start(iface);
            }
        }
    }
}

void flush_notes() {
    char line[kNoteLength + 1];
    for (;;) {
        uint32_t lost = 0;
        {
            const Guard guard;
            if (note_count == 0) {
                lost = notes_lost;
                notes_lost = 0;
                if (lost == 0) {
                    return;
                }
                line[0] = '\0';
            } else {
                memcpy(line, notes[0], sizeof(line));
                for (size_t i = 1; i < note_count; ++i) {
                    memcpy(notes[i - 1], notes[i], sizeof(notes[i]));
                }
                --note_count;
            }
        }
        if (lost != 0) {
            log::warn("net: %u log lines lost", lost);
            return;
        }
        size_t n = 0;
        while (n < kNoteLength && line[n] != '\0') {
            ++n;
        }
        log::info("%s", lib::StringView{line, n});
    }
}

void net_thread(void*) {
    uint64_t next_timer = 0;
    for (;;) {
        const bool polled = poll_devices();
        run_loopback();
        const uint64_t now = now_ms();
        if (now >= next_timer) {
            next_timer = now + kTimerPeriodMs;
            check_links();
            const Guard guard;
            arp_tick(now);
            tcp_tick(now);
            dhcp_tick(now);
        }
        flush_notes();
        const Guard guard;
        if (!work_pending && loopback_queue.m_count == 0) {
            const uint64_t until_timer = next_timer > now_ms() ? next_timer - now_ms() : 0;
            uint64_t wait = polled ? kPolledWaitMs : kIdleWaitMs;
            wait = until_timer < wait ? until_timer : wait;
            if (wait != 0) {
                static_cast<void>(sched::wait_for(thread_waiters, wait));
            }
        }
        work_pending = false;
    }
}

}  // namespace

// ---- Internal --------------------------------------------------------------------------------

namespace internal {

Packet* packet_alloc() {
    Packet* p = free_list;
    if (p == nullptr) {
        ++counters.m_no_buffers;
        return nullptr;
    }
    free_list = p->m_next;
    --free_count;
    p->m_next = nullptr;
    p->m_start = 0;
    p->m_size = 0;
    p->m_from_address = 0;
    p->m_from_port = 0;
    p->m_ttl = 0;
    p->m_time_us = 0;
    return p;
}

void packet_free(Packet* p) {
    if (p == nullptr) {
        return;
    }
    VALK_ASSERT(p >= pool && p < pool + kPoolSize, "net: freeing a packet not from the pool");
    p->m_next = free_list;
    free_list = p;
    ++free_count;
}

void free_queue(PacketQueue& queue) {
    while (Packet* p = queue.pop()) {
        packet_free(p);
    }
}

uint64_t now_ms() {
    return timer::uptime_ms();
}

void wake() {
    work_pending = true;
    sched::wake_all(thread_waiters);
}

void note(lib::StringView text) {
    if (note_count == kMaxNotes) {
        ++notes_lost;
        return;
    }
    copy_name(text, notes[note_count], kNoteLength + 1);
    ++note_count;
    wake();
}

void eth_output(Interface& iface, const uint8_t (&destination)[wire::kMacBytes], uint16_t type,
                Packet* p) {
    if (!p->push(wire::kEthernetHeader) || iface.m_device == nullptr || !iface.m_present) {
        ++iface.m_tx_dropped;
        packet_free(p);
        return;
    }
    uint8_t* frame = p->bytes();
    for (size_t i = 0; i < wire::kMacBytes; ++i) {
        frame[wire::kEthDestination + i] = destination[i];
        frame[wire::kEthSource + i] = iface.m_mac[i];
    }
    wire::store16(frame + wire::kEthType, type);
    if (p->m_size < wire::kEthernetMinFrame && p->tailroom() >= wire::kEthernetMinFrame) {
        memset(frame + p->m_size, 0, wire::kEthernetMinFrame - p->m_size);
        p->m_size = wire::kEthernetMinFrame;
    }
    const drivers::net::Status status =
        iface.m_device->transmit(lib::Span<const uint8_t>{frame, p->m_size});
    if (status == drivers::net::Status::kOk) {
        ++iface.m_tx_packets;
        iface.m_tx_bytes += p->m_size;
    } else {
        ++iface.m_tx_dropped;
    }
    packet_free(p);
}

void loopback_output(Packet* p) {
    Interface& lo = interfaces[kLoopback];
    if (loopback_queue.m_count >= kMaxLoopbackQueue) {
        ++lo.m_tx_dropped;
        packet_free(p);
        return;
    }
    ++lo.m_tx_packets;
    lo.m_tx_bytes += p->m_size;
    loopback_queue.push(p);
    wake();
}

}  // namespace internal

// ---- Public ----------------------------------------------------------------------------------

lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kInvalid:
        return "invalid argument";
    case Status::kNotReady:
        return "network stack not ready";
    case Status::kNoBuffers:
        return "no buffers";
    case Status::kTooMany:
        return "too many sockets or interfaces";
    case Status::kNotFound:
        return "not found";
    case Status::kNotPermitted:
        return "not the caller's socket";
    case Status::kTimedOut:
        return "timed out";
    case Status::kUnreachable:
        return "network unreachable";
    case Status::kRefused:
        return "connection refused";
    case Status::kReset:
        return "connection reset";
    case Status::kNotConnected:
        return "not connected";
    case Status::kAddressInUse:
        return "address in use";
    case Status::kHostNotFound:
        return "host not found";
    case Status::kTooLarge:
        return "message too long";
    case Status::kNoServer:
        return "no DNS server";
    }
    return "unknown";
}

lib::StringView method_name(Method method) {
    switch (method) {
    case Method::kNone:
        return "none";
    case Method::kStatic:
        return "static";
    case Method::kDhcp:
        return "DHCP";
    }
    return "?";
}

lib::StringView dhcp_state_name(DhcpState state) {
    switch (state) {
    case DhcpState::kOff:
        return "off";
    case DhcpState::kSelecting:
        return "selecting";
    case DhcpState::kRequesting:
        return "requesting";
    case DhcpState::kBound:
        return "bound";
    case DhcpState::kRenewing:
        return "renewing";
    case DhcpState::kFailed:
        return "no answer";
    }
    return "?";
}

void init(const Config& config) {
    VALK_ASSERT(!initialized, "net: init() twice");
    boot_config = config;
    pool = static_cast<Packet*>(heap::kmalloc(sizeof(Packet) * kPoolSize, 64));
    if (pool == nullptr) {
        log::error("net: no memory for %u packet buffers; networking off", kPoolSize);
        return;
    }
    for (size_t i = 0; i < kPoolSize; ++i) {
        Packet* p = new (&pool[i]) Packet{};
        p->m_next = free_list;
        free_list = p;
    }
    free_count = kPoolSize;
    Interface& lo = interfaces[kLoopback];
    lo.m_used = true;
    lo.m_loopback = true;
    lo.m_present = true;
    lo.m_up = true;
    copy_name("lo", lo.m_name, sizeof(lo.m_name));
    lo.m_address = 0x7F00'0001u;  // 127.0.0.1
    lo.m_netmask = 0xFF00'0000u;
    lo.m_method = Method::kStatic;
    lo.m_link = true;
    initialized = true;
    log::info("net: %u packet buffers of %u bytes; lo 127.0.0.1/8; %s", kPoolSize, kPacketBytes,
              config.m_static ? lib::StringView{"static address from the command line"}
              : config.m_dhcp ? lib::StringView{"DHCP on each interface"}
                              : lib::StringView{"no automatic configuration (nodhcp)"});
}

bool start() {
    if (!initialized) {
        return false;
    }
    sched::ThreadId id = 0;
    if (!sched::spawn("net", &net_thread, nullptr, id)) {
        return false;
    }
    log::info("net: thread %u \"net\" started", id);
    return true;
}

bool ready() {
    return initialized;
}

uint64_t time_us() {
    const Guard guard;
    const uint32_t divisor = drivers::pit::current_divisor();
    uint64_t us = 0;
    if (divisor == 0) {
        us = timer::uptime_ms() * 1000;
    } else {
        const uint64_t count = drivers::pit::read_count();  // 1..divisor, counting down
        const uint64_t cycles = timer::ticks() * divisor + (divisor - count);
        constexpr uint64_t kHz = drivers::pit::kInputFrequencyHz;
        us = cycles / kHz * 1'000'000 + (cycles % kHz) * 1'000'000 / kHz;
    }
    // A tick due but not yet counted makes the counter look early: never back.
    if (us < last_us) {
        us = last_us;
    }
    last_us = us;
    return us;
}

Status register_device(drivers::net::NetDevice& device, lib::StringView& name) {
    if (!initialized) {
        return Status::kNotReady;
    }
    const Guard guard;
    Interface* slot = nullptr;
    for (size_t i = 1; i < kMaxInterfaces && slot == nullptr; ++i) {
        if (interfaces[i].m_used && !interfaces[i].m_present &&
            interfaces[i].m_last_device == &device) {
            slot = &interfaces[i];
        }
    }
    for (size_t i = 1; i < kMaxInterfaces && slot == nullptr; ++i) {
        if (!interfaces[i].m_used) {
            slot = &interfaces[i];
            *slot = Interface{};
            lib::FixedString<kMaxInterfaceName> text;
            text.format("eth%u", i - 1);
            copy_name(text.view(), slot->m_name, sizeof(slot->m_name));
            slot->m_used = true;
        }
    }
    if (slot == nullptr) {
        return Status::kTooMany;
    }
    slot->m_present = true;
    slot->m_up = true;
    slot->m_device = &device;
    slot->m_last_device = &device;
    const drivers::net::MacAddress mac = device.mac();
    for (size_t i = 0; i < wire::kMacBytes; ++i) {
        slot->m_mac[i] = mac.m_bytes[i];
    }
    slot->m_link = device.link_up();
    device.set_event_handler(&on_device_event, nullptr);
    // The command line's address goes to the first Ethernet interface; every
    // other interface (and that one without ip=) asks DHCP.
    const bool first = slot == &interfaces[1];
    if (boot_config.m_static && first) {
        slot->m_address = boot_config.m_address;
        slot->m_netmask = boot_config.m_netmask;
        slot->m_gateway = boot_config.m_gateway;
        slot->m_dns = boot_config.m_dns;
        slot->m_method = Method::kStatic;
        arp_announce(*slot);
    } else if (boot_config.m_dhcp) {
        dhcp_start(*slot);
    }
    name = lib::StringView{slot->m_name};
    wake();
    return Status::kOk;
}

void unregister_device(drivers::net::NetDevice& device) {
    const Guard guard;
    for (size_t i = 1; i < kMaxInterfaces; ++i) {
        Interface& iface = interfaces[i];
        if (iface.m_used && iface.m_present && iface.m_device == &device) {
            device.set_event_handler(nullptr, nullptr);
            dhcp_stop(iface);
            arp_forget(iface);
            iface.m_present = false;
            iface.m_device = nullptr;
            iface.m_link = false;
            iface.m_address = 0;
            iface.m_netmask = 0;
            iface.m_gateway = 0;
            iface.m_dns = 0;
            lib::FixedString<kNoteLength> text;
            text.format("net: %s: device detached; interface down", lib::StringView{iface.m_name});
            note(text.view());
        }
    }
}

bool interface_info(size_t index, InterfaceInfo& out) {
    const Guard guard;
    size_t seen = 0;
    for (size_t i = 0; i < kMaxInterfaces; ++i) {
        const Interface& iface = interfaces[i];
        if (!iface.m_used) {
            continue;
        }
        if (seen++ != index) {
            continue;
        }
        out = InterfaceInfo{};
        copy_name(lib::StringView{iface.m_name}, out.m_name, sizeof(out.m_name));
        out.m_loopback = iface.m_loopback;
        out.m_present = iface.m_present;
        out.m_up = iface.m_up;
        out.m_address = iface.m_address;
        out.m_netmask = iface.m_netmask;
        out.m_gateway = iface.m_gateway;
        out.m_dns = iface.m_dns;
        out.m_method = iface.m_method;
        out.m_dhcp = iface.m_dhcp;
        out.m_lease_s = iface.m_lease_s;
        if (iface.m_dhcp == DhcpState::kBound || iface.m_dhcp == DhcpState::kRenewing) {
            const uint64_t held = (now_ms() - iface.m_lease_start_ms) / 1000;
            out.m_lease_left_s = held < iface.m_lease_s ? static_cast<uint32_t>(iface.m_lease_s - held) : 0;
        }
        out.m_mtu = static_cast<uint32_t>(iface.m_loopback ? 1500 : wire::kMtu);
        for (size_t b = 0; b < wire::kMacBytes; ++b) {
            out.m_mac[b] = iface.m_mac[b];
        }
        out.m_rx_packets = iface.m_rx_packets;
        out.m_tx_packets = iface.m_tx_packets;
        out.m_rx_bytes = iface.m_rx_bytes;
        out.m_tx_bytes = iface.m_tx_bytes;
        out.m_rx_dropped = iface.m_rx_dropped;
        out.m_tx_dropped = iface.m_tx_dropped;
        if (iface.m_loopback) {
            out.m_link = true;
            copy_name("loopback", out.m_model, sizeof(out.m_model));
        } else if (iface.m_present && iface.m_device != nullptr) {
            out.m_link = iface.m_device->link_up();
            out.m_speed_mbps = iface.m_device->speed_mbps();
            out.m_interrupts = iface.m_device->interrupt_driven();
            out.m_device = iface.m_device->counters();
            copy_name(iface.m_device->model(), out.m_model, sizeof(out.m_model));
        } else {
            copy_name("(detached)", out.m_model, sizeof(out.m_model));
        }
        return true;
    }
    return false;
}

Status interface_by_name(lib::StringView name, InterfaceInfo& out) {
    for (size_t i = 0; interface_info(i, out); ++i) {
        if (lib::StringView{out.m_name} == name) {
            return Status::kOk;
        }
    }
    return Status::kNotFound;
}

namespace {

[[nodiscard]] Interface* find_interface(lib::StringView name) {
    for (Interface& iface : interfaces) {
        if (iface.m_used && lib::StringView{iface.m_name} == name) {
            return &iface;
        }
    }
    return nullptr;
}

}  // namespace

Status configure(lib::StringView name, uint32_t address, uint32_t netmask, uint32_t gateway,
                 uint32_t dns) {
    const Guard guard;
    Interface* iface = find_interface(name);
    if (iface == nullptr) {
        return Status::kNotFound;
    }
    if (iface->m_loopback || address == 0 || (netmask != 0 && lib::mask_prefix(netmask) < 0)) {
        return Status::kInvalid;
    }
    dhcp_stop(*iface);
    arp_forget(*iface);
    iface->m_address = address;
    iface->m_netmask = netmask != 0 ? netmask : 0xFFFF'FF00u;
    iface->m_gateway = gateway;
    iface->m_dns = dns;
    iface->m_method = Method::kStatic;
    arp_announce(*iface);
    return Status::kOk;
}

Status start_dhcp(lib::StringView name) {
    const Guard guard;
    Interface* iface = find_interface(name);
    if (iface == nullptr) {
        return Status::kNotFound;
    }
    if (iface->m_loopback || !iface->m_present) {
        return Status::kInvalid;
    }
    arp_forget(*iface);
    iface->m_address = 0;
    iface->m_netmask = 0;
    iface->m_gateway = 0;
    iface->m_dns = 0;
    dhcp_start(*iface);
    wake();
    return Status::kOk;
}

Status set_up(lib::StringView name, bool up) {
    const Guard guard;
    Interface* iface = find_interface(name);
    if (iface == nullptr) {
        return Status::kNotFound;
    }
    if (iface->m_loopback && !up) {
        return Status::kInvalid;
    }
    iface->m_up = up;
    if (!up) {
        arp_forget(*iface);
    } else if (iface->m_address != 0) {
        arp_announce(*iface);
    }
    return Status::kOk;
}

Stats stats() {
    const Guard guard;
    Stats s = counters;
    s.m_packets_free = free_count;
    s.m_packets_total = static_cast<uint32_t>(kPoolSize);
    return s;
}

}  // namespace valk::net
