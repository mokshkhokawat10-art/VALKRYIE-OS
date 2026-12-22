// ARP (ROADMAP 12.4, RFC 826): the cache from IPv4 address to Ethernet address,
// requests and replies, packets held while an address is being resolved, and
// gratuitous announcements of our own address.
//
// - An entry is incomplete (a request is out; up to kMaxPending packets wait for
//   it) or resolved (good for kLifetimeMs). A request is repeated every
//   kRetryMs; after kMaxTries the entry and its packets are dropped (counted as
//   failed): TCP's retransmission or the caller's timeout then reports it.
// - A received ARP packet updates the sender's entry if there is one, and adds
//   one if the packet is addressed to us (RFC 826's merge); a request for our
//   address is answered.
// - The cache is full at kEntries: the resolved entry that expires first makes
//   room; incomplete ones are never evicted.

#include <stddef.h>
#include <stdint.h>

#include "lib/fixed_string.hpp"
#include "lib/inet.hpp"
#include "net/net.hpp"
#include "net/wire.hpp"
#include "net_internal.hpp"

namespace valk::net {

namespace {

using namespace internal;

constexpr size_t kEntries = 32;
constexpr uint64_t kLifetimeMs = 300'000;
constexpr uint64_t kRetryMs = 1000;
constexpr uint32_t kMaxTries = 3;
constexpr uint32_t kMaxPending = 4;

enum class EntryState : uint8_t { kFree, kIncomplete, kResolved };

struct Entry {
    EntryState m_state = EntryState::kFree;
    uint32_t m_ip = 0;
    uint8_t m_mac[wire::kMacBytes] = {};
    Interface* m_iface = nullptr;
    uint64_t m_expires = 0;
    uint64_t m_next_retry = 0;
    uint32_t m_tries = 0;
    PacketQueue m_pending;
};

constinit Entry entries[kEntries] = {};

[[nodiscard]] Entry* find(const Interface& iface, uint32_t ip) {
    for (Entry& e : entries) {
        if (e.m_state != EntryState::kFree && e.m_iface == &iface && e.m_ip == ip) {
            return &e;
        }
    }
    return nullptr;
}

void clear(Entry& e) {
    free_queue(e.m_pending);
    e = Entry{};
}

[[nodiscard]] Entry* allocate() {
    Entry* victim = nullptr;
    for (Entry& e : entries) {
        if (e.m_state == EntryState::kFree) {
            return &e;
        }
        if (e.m_state == EntryState::kResolved &&
            (victim == nullptr || e.m_expires < victim->m_expires)) {
            victim = &e;
        }
    }
    if (victim != nullptr) {
        clear(*victim);
    }
    return victim;
}

void send(Interface& iface, uint16_t operation, const uint8_t (&target_mac)[wire::kMacBytes],
          uint32_t target_ip, const uint8_t (&destination)[wire::kMacBytes]) {
    Packet* p = packet_alloc();
    if (p == nullptr) {
        return;
    }
    p->prepare_output();
    wire::ArpPacket a;
    a.m_operation = operation;
    for (size_t i = 0; i < wire::kMacBytes; ++i) {
        a.m_sender_mac[i] = iface.m_mac[i];
        a.m_target_mac[i] = target_mac[i];
    }
    a.m_sender_ip = iface.m_address;
    a.m_target_ip = target_ip;
    wire::build_arp(p->bytes(), a);
    p->m_size = wire::kArpBytes;
    if (operation == wire::kArpRequest) {
        ++counters.m_arp_requests;
    } else {
        ++counters.m_arp_replies;
    }
    eth_output(iface, destination, wire::kEtherTypeArp, p);
}

void request(Interface& iface, uint32_t ip) {
    constexpr uint8_t kUnknown[wire::kMacBytes] = {};
    send(iface, wire::kArpRequest, kUnknown, ip, kBroadcastMac);
}

// The sender's address learnt: its entry resolved, its packets sent.
void merge(Interface& iface, uint32_t ip, const uint8_t (&mac)[wire::kMacBytes], bool create) {
    if (ip == 0 || ip == iface.m_address) {
        return;
    }
    Entry* e = find(iface, ip);
    if (e == nullptr) {
        if (!create) {
            return;
        }
        e = allocate();
        if (e == nullptr) {
            return;
        }
        e->m_iface = &iface;
        e->m_ip = ip;
    }
    const bool was_incomplete = e->m_state == EntryState::kIncomplete;
    e->m_state = EntryState::kResolved;
    for (size_t i = 0; i < wire::kMacBytes; ++i) {
        e->m_mac[i] = mac[i];
    }
    e->m_expires = now_ms() + kLifetimeMs;
    e->m_tries = 0;
    while (Packet* p = e->m_pending.pop()) {
        eth_output(iface, e->m_mac, wire::kEtherTypeIpv4, p);
    }
    if (was_incomplete) {
        lib::FixedString<96> text;
        text.format("net: %s: arp: %s is at %s", lib::StringView{iface.m_name},
                    lib::format_ipv4(ip).view(), lib::format_mac(mac).view());
        note(text.view());
    }
}

[[nodiscard]] bool broadcast_for(const Interface& iface, uint32_t ip) {
    return ip == wire::kBroadcast ||
           (iface.m_netmask != 0 && iface.m_netmask != wire::kBroadcast &&
            ip == (iface.m_address | ~iface.m_netmask));
}

}  // namespace

namespace internal {

void arp_input(Interface& iface, Packet* p) {
    wire::ArpPacket a;
    if (!wire::parse_arp(p->bytes(), p->m_size, a)) {
        ++iface.m_rx_dropped;
        packet_free(p);
        return;
    }
    packet_free(p);
    ++counters.m_arp_in;
    if (iface.m_address == 0) {
        return;  // nothing to answer for yet
    }
    const bool for_us = a.m_target_ip == iface.m_address;
    merge(iface, a.m_sender_ip, a.m_sender_mac, for_us);
    if (for_us && a.m_operation == wire::kArpRequest) {
        send(iface, wire::kArpReply, a.m_sender_mac, a.m_sender_ip, a.m_sender_mac);
    }
}

void arp_send(Interface& iface, uint32_t next_hop, Packet* p) {
    if (broadcast_for(iface, next_hop)) {
        eth_output(iface, kBroadcastMac, wire::kEtherTypeIpv4, p);
        return;
    }
    const uint64_t now = now_ms();
    Entry* e = find(iface, next_hop);
    if (e != nullptr && e->m_state == EntryState::kResolved && now < e->m_expires) {
        eth_output(iface, e->m_mac, wire::kEtherTypeIpv4, p);
        return;
    }
    if (e == nullptr) {
        e = allocate();
        if (e == nullptr) {
            ++iface.m_tx_dropped;  // every entry is waiting for an answer
            packet_free(p);
            return;
        }
        e->m_iface = &iface;
        e->m_ip = next_hop;
    }
    if (e->m_state != EntryState::kIncomplete) {
        e->m_state = EntryState::kIncomplete;  // new, or expired: ask again
        e->m_tries = 0;
    }
    if (e->m_pending.m_count >= kMaxPending) {
        packet_free(e->m_pending.pop());
        ++iface.m_tx_dropped;
    }
    e->m_pending.push(p);
    if (e->m_tries == 0) {
        request(iface, next_hop);
        e->m_tries = 1;
        e->m_next_retry = now + kRetryMs;
    }
}

void arp_announce(Interface& iface) {
    if (!iface.m_present || iface.m_device == nullptr || iface.m_address == 0) {
        return;
    }
    request(iface, iface.m_address);  // gratuitous: sender and target are us
}

void arp_tick(uint64_t now) {
    for (Entry& e : entries) {
        if (e.m_state == EntryState::kIncomplete && now >= e.m_next_retry) {
            if (e.m_tries >= kMaxTries) {
                ++counters.m_arp_failed;
                lib::FixedString<96> text;
                text.format("net: %s: arp: no answer for %s after %u requests",
                            lib::StringView{e.m_iface->m_name}, lib::format_ipv4(e.m_ip).view(),
                            e.m_tries);
                note(text.view());
                clear(e);
            } else {
                request(*e.m_iface, e.m_ip);
                ++e.m_tries;
                e.m_next_retry = now + kRetryMs;
            }
        } else if (e.m_state == EntryState::kResolved && now >= e.m_expires) {
            clear(e);
        }
    }
}

void arp_forget(const Interface& iface) {
    for (Entry& e : entries) {
        if (e.m_state != EntryState::kFree && e.m_iface == &iface) {
            clear(e);
        }
    }
}

}  // namespace internal

bool arp_entry(size_t index, ArpInfo& out) {
    const Guard guard;
    const uint64_t now = now_ms();
    size_t seen = 0;
    for (const Entry& e : entries) {
        if (e.m_state == EntryState::kFree || seen++ != index) {
            continue;
        }
        out = ArpInfo{};
        out.m_address = e.m_ip;
        for (size_t i = 0; i < wire::kMacBytes; ++i) {
            out.m_mac[i] = e.m_mac[i];
        }
        out.m_state = e.m_state == EntryState::kResolved ? ArpState::kResolved
                                                         : ArpState::kIncomplete;
        const lib::StringView name{e.m_iface->m_name};
        for (size_t i = 0; i < name.size() && i < kMaxInterfaceName; ++i) {
            out.m_interface[i] = name[i];
        }
        out.m_expires_s =
            e.m_state == EntryState::kResolved && e.m_expires > now
                ? static_cast<uint32_t>((e.m_expires - now) / 1000)
                : 0;
        out.m_waiting = e.m_pending.m_count;
        return true;
    }
    return false;
}

}  // namespace valk::net
