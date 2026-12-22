#pragma once

// Networking for applications (ROADMAP 12.10, ARCHITECTURE.md §9): sockets, name
// resolution and ping over system calls 24-33.
//
//     const auto to = ulib::resolve_one("example.com", 5000);
//     const auto socket = ulib::socket(ulib::SocketType::kTcp);
//     ulib::connect(socket.value(), {to.value(), 80}, 5000);
//     ulib::send_all(socket.value(), "GET / HTTP/1.0\r\n\r\n");
//     while (ulib::receive(socket.value(), buffer, sizeof(buffer), 5000).value_or(0) > 0) ...
//
// - Addresses are IPv4 in host byte order (10.0.2.2 is 0x0A000202);
//   lib::parse_ipv4() and lib::format_ipv4() (lib/inet.hpp) turn them into text.
// - A socket is not a file descriptor: read(), write() and close() do not take
//   one. The kernel closes a program's sockets when it ends.
// - Timeouts are in milliseconds; 0 does not wait, kWaitForever has no limit.
// - No TTL or other socket options, no non-blocking connect, no waiting for
//   several sockets at once.

#include <stddef.h>
#include <stdint.h>

#include "lib/inet.hpp"
#include "lib/string_view.hpp"
#include "syscall/abi.hpp"
#include "user/result.hpp"

namespace valk::ulib {

using Socket = uint64_t;

using syscall::kWaitForever;

enum class SocketType : uint64_t {
    kUdp = syscall::kSocketUdp,
    kTcp = syscall::kSocketTcp,
    kIcmp = syscall::kSocketIcmp,
};

struct Endpoint {
    uint32_t m_address = 0;
    uint16_t m_port = 0;
};

// A new socket. kTooManyFiles beyond syscall::kMaxSockets, kNotSupported without
// the network stack.
[[nodiscard]] Result<Socket> socket(SocketType type);

// The local port, UDP and TCP; 0 for any free one. kAddressInUse.
[[nodiscard]] Result<Done> bind(Socket socket, uint16_t port);

// TCP: opens the connection. kRefused, kTimedOut, kUnreachable. UDP: the
// destination of send(), and the only source receive() then takes.
[[nodiscard]] Result<Done> connect(Socket socket, Endpoint to, uint64_t timeout_ms);

// TCP: waits for connections on the bound port; accept() gives the next one.
[[nodiscard]] Result<Done> listen(Socket socket, uint32_t backlog = 4);
[[nodiscard]] Result<Socket> accept(Socket listener, uint64_t timeout_ms);

// TCP: some or all of the bytes, and how many; kTimedOut if the send buffer stayed
// full for a second. UDP: one datagram to the
// connected destination.
[[nodiscard]] Result<size_t> send(Socket socket, const void* data, size_t size);
// UDP: one datagram to `to`.
[[nodiscard]] Result<size_t> send_to(Socket socket, const void* data, size_t size, Endpoint to);
// TCP: every byte, waiting for room; kTimedOut after 30 s in which the peer took none.
[[nodiscard]] Result<Done> send_all(Socket socket, const void* data, size_t size);
[[nodiscard]] Result<Done> send_all(Socket socket, lib::StringView text);

// TCP: what has arrived; 0 once the peer has closed. UDP: one datagram, cut to
// `size`. kTimedOut when nothing came.
[[nodiscard]] Result<size_t> receive(Socket socket, void* buffer, size_t size,
                                     uint64_t timeout_ms);

struct Sender {
    Endpoint m_from;
    uint8_t m_ttl = 0;
    uint64_t m_time_us = 0;  // when the kernel took it in, as time_us()
};
[[nodiscard]] Result<size_t> receive_from(Socket socket, void* buffer, size_t size,
                                          uint64_t timeout_ms, Sender& sender);

// TCP: what was sent still goes out, then the connection ends on its own.
[[nodiscard]] Result<Done> close_socket(Socket socket);

// The addresses of `name` (or of a dotted quad, itself): kHostNotFound,
// kTimedOut, kUnreachable without a DNS server, kInvalidArgument for what is no
// host name.
struct Addresses {
    size_t m_count = 0;
    uint32_t m_list[syscall::kMaxResolved] = {};
};
[[nodiscard]] Result<Addresses> resolve(const char* name, uint64_t timeout_ms);
[[nodiscard]] Result<uint32_t> resolve_one(const char* name, uint64_t timeout_ms);

// Microseconds since boot.
[[nodiscard]] uint64_t time_us();

// One echo request with `payload` bytes of data (at most kMaxPingPayload) through
// an ICMP socket, and its reply.
inline constexpr size_t kMaxPingPayload = 1400;
struct EchoReply {
    uint32_t m_from = 0;
    uint32_t m_bytes = 0;  // the ICMP message's
    uint32_t m_rtt_us = 0;
    uint8_t m_ttl = 0;
    bool m_intact = false;  // the data came back as it was sent
};
[[nodiscard]] Result<EchoReply> ping(Socket icmp, uint32_t address, uint16_t sequence,
                                     size_t payload, uint64_t timeout_ms);

}  // namespace valk::ulib
