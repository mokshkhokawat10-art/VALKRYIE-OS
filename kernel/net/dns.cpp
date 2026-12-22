// The DNS stub resolver (ROADMAP 12.9, RFC 1035; messages: include/net/dns.hpp):
// A records of a name from the first interface's DNS server, over UDP, with a
// cache.
//
// - A dotted quad is its own answer, "localhost" is 127.0.0.1; other names must
//   pass dns::valid_name().
// - The query goes out up to three times, a third of the caller's timeout apart
//   (at least 500 ms); an answer must come from the server's port 53 and carry
//   the query's id, else it is ignored.
// - Answers are cached for their TTL (5 s to 1 h), names that do not exist
//   (NXDOMAIN, or no A record) for 30 s. 16 entries, names up to 63 characters;
//   the oldest entry makes room.
// - No TCP fallback for truncated answers, no IPv6, no search domains, no
//   DNSSEC; the server is trusted as it is.

#include <stddef.h>
#include <stdint.h>

#include "lib/fixed_string.hpp"
#include "lib/inet.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "net/dns.hpp"
#include "net/net.hpp"
#include "net_internal.hpp"

namespace valk::net {

namespace {

using namespace internal;

constexpr size_t kCacheEntries = 16;
constexpr size_t kCachedName = 63;
constexpr uint32_t kMinTtl = 5;
constexpr uint32_t kMaxTtl = 3600;
constexpr uint64_t kNegativeMs = 30'000;
constexpr uint32_t kTries = 3;
constexpr uint32_t kMinTryMs = 500;

struct CacheEntry {
    bool m_used = false;
    char m_name[kCachedName + 1] = {};
    size_t m_length = 0;
    uint32_t m_addresses[kMaxResolved] = {};
    size_t m_count = 0;
    uint64_t m_expires = 0;
    bool m_negative = false;
};

constinit CacheEntry cache[kCacheEntries] = {};
constinit uint16_t query_counter = 0;

[[nodiscard]] char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

// The name without a trailing dot, compared without case.
[[nodiscard]] lib::StringView bare(lib::StringView name) {
    return !name.empty() && name[name.size() - 1] == '.' ? name.substr(0, name.size() - 1) : name;
}

[[nodiscard]] bool same(const CacheEntry& e, lib::StringView name) {
    if (e.m_length != name.size()) {
        return false;
    }
    for (size_t i = 0; i < name.size(); ++i) {
        if (e.m_name[i] != lower(name[i])) {
            return false;
        }
    }
    return true;
}

// Locked.
[[nodiscard]] CacheEntry* cached(lib::StringView name, uint64_t now) {
    for (CacheEntry& e : cache) {
        if (e.m_used && same(e, name)) {
            if (now >= e.m_expires) {
                e = CacheEntry{};
                return nullptr;
            }
            return &e;
        }
    }
    return nullptr;
}

// Locked.
void remember(lib::StringView name, const uint32_t* addresses, size_t count, uint64_t lifetime_ms,
              bool negative) {
    if (name.size() > kCachedName) {
        return;
    }
    CacheEntry* slot = nullptr;
    for (CacheEntry& e : cache) {
        if (e.m_used && same(e, name)) {
            slot = &e;
            break;
        }
    }
    for (CacheEntry& e : cache) {
        if (slot == nullptr && !e.m_used) {
            slot = &e;
        }
    }
    if (slot == nullptr) {
        slot = &cache[0];
        for (CacheEntry& e : cache) {
            if (e.m_expires < slot->m_expires) {
                slot = &e;
            }
        }
    }
    *slot = CacheEntry{};
    slot->m_used = true;
    for (size_t i = 0; i < name.size(); ++i) {
        slot->m_name[i] = lower(name[i]);
    }
    slot->m_length = name.size();
    for (size_t i = 0; i < count && i < kMaxResolved; ++i) {
        slot->m_addresses[i] = addresses[i];
    }
    slot->m_count = count;
    slot->m_negative = negative;
    slot->m_expires = now_ms() + lifetime_ms;
}

[[nodiscard]] uint32_t dns_server() {
    for (size_t i = 1; i < kMaxInterfaces; ++i) {
        if (interfaces[i].configured() && interfaces[i].m_dns != 0) {
            return interfaces[i].m_dns;
        }
    }
    return 0;
}

}  // namespace

Status resolve(lib::StringView name, uint32_t owner, uint32_t timeout_ms,
               uint32_t (&addresses)[kMaxResolved], size_t& count) {
    count = 0;
    if (lib::parse_ipv4(name, addresses[0])) {
        count = 1;
        return Status::kOk;
    }
    name = bare(name);
    if (name == "localhost") {
        addresses[0] = 0x7F00'0001u;
        count = 1;
        return Status::kOk;
    }
    if (!dns::valid_name(name)) {
        return Status::kInvalid;
    }
    uint32_t server = 0;
    uint16_t id = 0;
    {
        const Guard guard;
        if (const CacheEntry* e = cached(name, now_ms()); e != nullptr) {
            ++counters.m_dns_cache_hits;
            if (e->m_negative) {
                return Status::kHostNotFound;
            }
            for (size_t i = 0; i < e->m_count; ++i) {
                addresses[i] = e->m_addresses[i];
            }
            count = e->m_count;
            return Status::kOk;
        }
        server = dns_server();
        ++counters.m_dns_queries;
        query_counter = static_cast<uint16_t>(query_counter + 0x9E37);
        id = static_cast<uint16_t>(time_us() ^ query_counter);
    }
    if (server == 0) {
        return Status::kNoServer;
    }
    SocketId socket = kNoSocket;
    Status status = socket_open(SocketType::kUdp, owner, socket);
    if (status != Status::kOk) {
        return status;
    }
    status = socket_bind(socket, owner, 0);
    uint8_t query[dns::kMaxMessage];
    const size_t query_size = dns::build_query(query, id, name);
    const Endpoint to{server, dns::kPort};
    const uint32_t per_try = timeout_ms / kTries > kMinTryMs ? timeout_ms / kTries : kMinTryMs;
    dns::Answer answer;
    dns::Parse parsed = dns::Parse::kTooShort;
    bool answered = false;
    for (uint32_t attempt = 0; attempt < kTries && status == Status::kOk && !answered; ++attempt) {
        size_t sent = 0;
        status = socket_send(socket, owner, lib::Span<const uint8_t>{query, query_size}, &to, 0,
                             sent);
        const uint64_t deadline = now_ms() + per_try;
        while (status == Status::kOk) {
            const uint64_t now = now_ms();
            if (now >= deadline) {
                break;
            }
            uint8_t reply[dns::kMaxMessage];
            size_t received = 0;
            Received from;
            const Status got = socket_receive(socket, owner, lib::Span<uint8_t>{reply},
                                              static_cast<uint32_t>(deadline - now), received,
                                              &from);
            if (got == Status::kTimedOut) {
                break;
            }
            if (got != Status::kOk) {
                status = got;
                break;
            }
            if (from.m_from.m_address != server || from.m_from.m_port != dns::kPort) {
                continue;
            }
            parsed = dns::parse_response(reply, received, id, answer);
            if (parsed == dns::Parse::kWrongId || parsed == dns::Parse::kNotResponse) {
                continue;
            }
            answered = true;
            break;
        }
    }
    static_cast<void>(socket_close(socket, owner));
    if (status != Status::kOk) {
        return status;
    }
    if (!answered) {
        return Status::kTimedOut;
    }
    const Guard guard;
    switch (parsed) {
    case dns::Parse::kOk: {
        const uint32_t ttl = answer.m_ttl < kMinTtl ? kMinTtl : answer.m_ttl > kMaxTtl ? kMaxTtl
                                                                                       : answer.m_ttl;
        remember(name, answer.m_addresses, answer.m_count, uint64_t{ttl} * 1000, false);
        for (size_t i = 0; i < answer.m_count; ++i) {
            addresses[i] = answer.m_addresses[i];
        }
        count = answer.m_count;
        return Status::kOk;
    }
    case dns::Parse::kNameError:
    case dns::Parse::kNoAddress:
        remember(name, nullptr, 0, kNegativeMs, true);
        return Status::kHostNotFound;
    default: {
        lib::FixedString<120> text;
        text.format("net: dns: %s from %s: %s", name, lib::format_ipv4(server).view(),
                    dns::parse_name(parsed));
        note(text.view());
        return Status::kHostNotFound;
    }
    }
}

bool dns_cache_entry(size_t index, DnsCacheInfo& out) {
    const Guard guard;
    const uint64_t now = now_ms();
    size_t seen = 0;
    for (const CacheEntry& e : cache) {
        if (!e.m_used || now >= e.m_expires || seen++ != index) {
            continue;
        }
        out = DnsCacheInfo{};
        for (size_t i = 0; i < e.m_length && i + 1 < sizeof(out.m_name); ++i) {
            out.m_name[i] = e.m_name[i];
        }
        out.m_address = e.m_count > 0 ? e.m_addresses[0] : 0;
        out.m_expires_s = static_cast<uint32_t>((e.m_expires - now) / 1000);
        out.m_negative = e.m_negative;
        return true;
    }
    return false;
}

}  // namespace valk::net
