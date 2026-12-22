// Networking (ROADMAP 12.10, include/user/net.hpp): the socket calls as functions,
// and ping on top of them.

#include "user/net.hpp"

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"
#include "syscall/abi.hpp"
#include "user/result.hpp"
#include "user/syscall.hpp"

namespace valk::ulib {

namespace {

using syscall::Number;

constexpr size_t kIcmpHeader = 8;
constexpr uint8_t kEchoRequest = 8;
// send_all(): how long the peer may take nothing.
constexpr uint64_t kSendStallUs = 30'000'000;

// ping()'s messages: .bss, not the stack. Programs have one thread.
constinit uint8_t request[kIcmpHeader + kMaxPingPayload] = {};
constinit uint8_t reply[kIcmpHeader + kMaxPingPayload] = {};

[[nodiscard]] uint64_t address_of(const void* pointer) {
    return reinterpret_cast<uintptr_t>(pointer);
}

[[nodiscard]] Result<Done> done(int64_t raw) {
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    return Done{};
}

[[nodiscard]] Result<size_t> size_or_error(int64_t raw) {
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    return static_cast<size_t>(raw);
}

}  // namespace

Result<Socket> socket(SocketType type) {
    return to_result(raw_syscall(Number::kSocketOpen, static_cast<uint64_t>(type)));
}

Result<Done> bind(Socket socket, uint16_t port) {
    return done(raw_syscall(Number::kSocketBind, socket, port));
}

Result<Done> connect(Socket socket, Endpoint to, uint64_t timeout_ms) {
    return done(raw_syscall(Number::kSocketConnect, socket, to.m_address, to.m_port, timeout_ms));
}

Result<Done> listen(Socket socket, uint32_t backlog) {
    return done(raw_syscall(Number::kSocketListen, socket, backlog));
}

Result<Socket> accept(Socket listener, uint64_t timeout_ms) {
    return to_result(raw_syscall(Number::kSocketAccept, listener, timeout_ms));
}

Result<size_t> send(Socket socket, const void* data, size_t size) {
    return size_or_error(raw_syscall(Number::kSocketSend, socket, address_of(data), size));
}

Result<size_t> send_to(Socket socket, const void* data, size_t size, Endpoint to) {
    return size_or_error(raw_syscall(Number::kSocketSend, socket, address_of(data), size,
                                     to.m_address, to.m_port));
}

Result<Done> send_all(Socket socket, const void* data, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    size_t at = 0;
    uint64_t progress = time_us();
    while (at < size) {
        const Result<size_t> sent = send(socket, bytes + at, size - at);
        if (!sent.ok()) {
            // One call waits a second for room; a slow peer may need more of them.
            if (sent.error() == Error::kTimedOut && time_us() - progress < kSendStallUs) {
                continue;
            }
            return sent.error();
        }
        if (sent.value() == 0) {
            return Error::kBadResult;  // no progress: the kernel broke its promise
        }
        at += sent.value();
        progress = time_us();
    }
    return Done{};
}

Result<Done> send_all(Socket socket, lib::StringView text) {
    return send_all(socket, text.data(), text.size());
}

Result<size_t> receive(Socket socket, void* buffer, size_t size, uint64_t timeout_ms) {
    return size_or_error(raw_syscall(Number::kSocketReceive, socket, address_of(buffer), size, 0,
                                     timeout_ms));
}

Result<size_t> receive_from(Socket socket, void* buffer, size_t size, uint64_t timeout_ms,
                            Sender& sender) {
    syscall::SocketAddressRecord record{};
    const Result<size_t> got =
        size_or_error(raw_syscall(Number::kSocketReceive, socket, address_of(buffer), size,
                                  address_of(&record), timeout_ms));
    if (got.ok()) {
        sender.m_from = Endpoint{record.m_address, record.m_port};
        sender.m_ttl = record.m_ttl;
        sender.m_time_us = record.m_time_us;
    }
    return got;
}

Result<Done> close_socket(Socket socket) {
    return done(raw_syscall(Number::kSocketClose, socket));
}

Result<Addresses> resolve(const char* name, uint64_t timeout_ms) {
    syscall::ResolveRecord record{};
    const int64_t raw = raw_syscall(Number::kResolve, address_of(name), address_of(&record),
                                    sizeof(record), timeout_ms);
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    if (raw == 0 || record.m_count != static_cast<uint64_t>(raw) ||
        record.m_count > syscall::kMaxResolved) {
        return Error::kBadResult;
    }
    Addresses out;
    out.m_count = record.m_count;
    for (size_t i = 0; i < out.m_count; ++i) {
        out.m_list[i] = record.m_addresses[i];
    }
    return out;
}

Result<uint32_t> resolve_one(const char* name, uint64_t timeout_ms) {
    const Result<Addresses> all = resolve(name, timeout_ms);
    if (!all.ok()) {
        return all.error();
    }
    return all.value().m_list[0];
}

uint64_t time_us() {
    return static_cast<uint64_t>(raw_syscall(Number::kTimeMicros));
}

Result<EchoReply> ping(Socket icmp, uint32_t address, uint16_t sequence, size_t payload,
                       uint64_t timeout_ms) {
    if (payload > kMaxPingPayload) {
        return Error::kMessageTooLong;
    }
    const size_t size = kIcmpHeader + payload;
    for (size_t i = 0; i < kIcmpHeader; ++i) {
        request[i] = 0;  // the kernel fills in the checksum and the identifier
    }
    request[0] = kEchoRequest;
    request[6] = static_cast<uint8_t>(sequence >> 8);
    request[7] = static_cast<uint8_t>(sequence);
    for (size_t i = 0; i < payload; ++i) {
        request[kIcmpHeader + i] = static_cast<uint8_t>('a' + (i + sequence) % 26);
    }
    const uint64_t start = time_us();
    if (const Result<size_t> sent = send_to(icmp, request, size, Endpoint{address, 0});
        !sent.ok()) {
        return sent.error();
    }
    const uint64_t deadline = start + timeout_ms * 1000;
    for (;;) {
        const uint64_t now = time_us();
        if (now >= deadline) {
            return Error::kTimedOut;
        }
        Sender sender;
        const Result<size_t> got =
            receive_from(icmp, reply, sizeof(reply), (deadline - now + 999) / 1000, sender);
        if (!got.ok()) {
            return got.error();
        }
        // A late reply to an earlier request, or another host's: not this one.
        if (got.value() < kIcmpHeader || sender.m_from.m_address != address ||
            reply[6] != request[6] || reply[7] != request[7]) {
            continue;
        }
        EchoReply out;
        out.m_from = sender.m_from.m_address;
        out.m_bytes = static_cast<uint32_t>(got.value());
        out.m_ttl = sender.m_ttl;
        out.m_rtt_us =
            sender.m_time_us > start ? static_cast<uint32_t>(sender.m_time_us - start) : 0;
        out.m_intact = got.value() == size;
        for (size_t i = kIcmpHeader; i < size && out.m_intact; ++i) {
            out.m_intact = reply[i] == request[i];
        }
        return out;
    }
}

}  // namespace valk::ulib
