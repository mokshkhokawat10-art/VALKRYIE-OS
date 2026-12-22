// nettest (ROADMAP 12.10): checks the socket calls against what the ABI promises,
// refusals included, over the loopback interface, so it needs no network card. One
// line per group; exit code 0 if all hold, the first that does not aborts (127).

#include "user/ulib.hpp"

using namespace valk;

namespace {

using ulib::Endpoint;
using ulib::Error;
using ulib::Socket;
using ulib::SocketType;
using syscall::Number;

constexpr uint32_t kLocal = 0x7F00'0001u;  // 127.0.0.1
constexpr uint64_t kKernelAddress = 0xFFFF'8000'0000'0000;
constexpr uint64_t kUnmapped = 0x1000'0000;
constexpr uint16_t kUdpPort = 7001;
constexpr uint16_t kTcpPort = 7002;
constexpr uint16_t kClosedPort = 7003;
constexpr uint16_t kChildPort = 7004;
constexpr size_t kBulkBytes = 200'000;
constexpr uint32_t kRounds = 100;  // more than the kernel has sockets
constexpr int32_t kChildHeld = 9;

constinit uint8_t out[4096] = {};
constinit uint8_t in[4096] = {};

template <typename T>
[[nodiscard]] T must(const ulib::Result<T>& result, lib::StringView what) {
    if (!result.ok()) {
        ulib::println("nettest: %s: %s", what, ulib::error_name(result.error()));
        ulib::abort("a call failed");
    }
    return result.value();
}

template <typename T>
void refused(const ulib::Result<T>& result, Error expected, lib::StringView what) {
    if (result.ok() || result.error() != expected) {
        ulib::println("nettest: %s: got %s, expected %s", what,
                      result.ok() ? lib::StringView{"success"} : ulib::error_name(result.error()),
                      ulib::error_name(expected));
        ulib::abort("a call was not refused as it should be");
    }
}

[[nodiscard]] ulib::Result<uint64_t> raw(Number number, uint64_t a1, uint64_t a2 = 0,
                                         uint64_t a3 = 0, uint64_t a4 = 0, uint64_t a5 = 0) {
    return ulib::to_result(ulib::raw_syscall(number, a1, a2, a3, a4, a5));
}

[[nodiscard]] uint64_t address_of(const void* pointer) {
    return reinterpret_cast<uintptr_t>(pointer);
}

void close(Socket socket) {
    static_cast<void>(must(ulib::close_socket(socket), "close"));
}

[[nodiscard]] bool same(const uint8_t* a, const uint8_t* b, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] uint8_t pattern(size_t at) {
    return static_cast<uint8_t>(at * 7 + (at >> 8));
}

void check_refusals() {
    refused(raw(Number::kSocketOpen, 0), Error::kInvalidArgument, "socket type 0");
    refused(raw(Number::kSocketOpen, 4), Error::kInvalidArgument, "socket type 4");
    refused(ulib::close_socket(0), Error::kBadDescriptor, "closing handle 0");
    refused(ulib::close_socket(12345), Error::kBadDescriptor, "closing a made-up handle");
    refused(ulib::close_socket(~uint64_t{0}), Error::kBadDescriptor, "closing handle 2^64-1");

    const Socket udp = must(ulib::socket(SocketType::kUdp), "a UDP socket");
    const Socket tcp = must(ulib::socket(SocketType::kTcp), "a TCP socket");
    refused(raw(Number::kSocketBind, udp, 65536), Error::kInvalidArgument, "port 65536");
    refused(ulib::listen(udp), Error::kInvalidArgument, "listen() on UDP");
    refused(ulib::listen(tcp), Error::kInvalidArgument, "listen() without a port");
    refused(ulib::accept(tcp, 0), Error::kInvalidArgument, "accept() without listen()");
    refused(ulib::send(udp, out, 1), Error::kNotConnected, "send() without a destination");
    refused(ulib::send(tcp, out, 1), Error::kNotConnected, "send() without a connection");
    refused(ulib::connect(tcp, {kLocal, 0}, 100), Error::kInvalidArgument, "TCP port 0");
    refused(ulib::connect(tcp, {0, 80}, 100), Error::kInvalidArgument, "address 0");
    refused(raw(Number::kSocketConnect, udp, uint64_t{1} << 32, 80, 0), Error::kInvalidArgument,
            "a 33-bit address");
    refused(raw(Number::kSocketReceive, udp, address_of(in), 16, 0, uint64_t{1} << 40),
            Error::kInvalidArgument, "a timeout of 35 years");
    refused(ulib::receive(udp, in, 0, 0), Error::kInvalidArgument, "receiving into 0 bytes");

    refused(raw(Number::kSocketSend, udp, kKernelAddress, 8, kLocal, 9), Error::kBadAddress,
            "sending kernel memory");
    refused(raw(Number::kSocketSend, udp, kUnmapped, 8, kLocal, 9), Error::kBadAddress,
            "sending unmapped memory");
    refused(raw(Number::kSocketReceive, udp, kKernelAddress, 8, 0, 0), Error::kBadAddress,
            "receiving into kernel memory");
    refused(raw(Number::kSocketReceive, udp, address_of(in), 8, kKernelAddress, 0),
            Error::kBadAddress, "the sender into kernel memory");
    refused(raw(Number::kResolve, kKernelAddress, address_of(in), 24, 0), Error::kBadAddress,
            "a name in kernel memory");
    refused(raw(Number::kResolve, address_of("localhost"), kKernelAddress, 24, 0),
            Error::kBadAddress, "addresses into kernel memory");
    refused(raw(Number::kResolve, address_of("localhost"), address_of(in), 23, 0),
            Error::kInvalidArgument, "a short record");
    close(udp);
    close(tcp);
    refused(ulib::bind(udp, 1), Error::kBadDescriptor, "a closed handle");
    ulib::println("nettest: bad types, handles, ports, timeouts and pointers refused");
}

void check_names() {
    ulib::require(must(ulib::resolve_one("localhost", 0), "localhost") == kLocal, "localhost");
    ulib::require(must(ulib::resolve_one("10.1.2.3", 0), "a dotted quad") == 0x0A01'0203u,
                  "a dotted quad is its own answer");
    refused(ulib::resolve("bad..name", 0), Error::kInvalidArgument, "a malformed name");
    refused(ulib::resolve("", 0), Error::kInvalidArgument, "an empty name");
    const uint64_t first = ulib::time_us();
    uint64_t last = first;
    for (int i = 0; i < 1000; ++i) {
        const uint64_t now = ulib::time_us();
        ulib::require(now >= last, "time_us() never goes back");
        last = now;
    }
    ulib::require(last > first, "time_us() advances");
    ulib::println("nettest: names and the microsecond clock");
}

void check_udp() {
    const Socket server = must(ulib::socket(SocketType::kUdp), "the server");
    const Socket client = must(ulib::socket(SocketType::kUdp), "the client");
    static_cast<void>(must(ulib::bind(server, kUdpPort), "bind"));
    refused(ulib::bind(client, kUdpPort), Error::kAddressInUse, "a port in use");
    refused(ulib::receive(server, in, sizeof(in), 0), Error::kTimedOut, "nothing there yet");
    const uint64_t start = ulib::uptime_ms();
    refused(ulib::receive(server, in, sizeof(in), 100), Error::kTimedOut, "100 ms of nothing");
    ulib::require(ulib::uptime_ms() - start >= 90, "receive() waits its time");

    constexpr size_t kSizes[] = {1, 1000, syscall::kMaxDatagram, 0};
    for (const size_t size : kSizes) {
        for (size_t i = 0; i < size; ++i) {
            out[i] = pattern(i + size);
        }
        ulib::require(must(ulib::send_to(client, out, size, {kLocal, kUdpPort}), "send") == size,
                      "a datagram goes whole");
        ulib::Sender from;
        ulib::require(must(ulib::receive_from(server, in, sizeof(in), 1000, from), "receive") ==
                              size &&
                          same(in, out, size),
                      "the datagram arrives as sent");
        ulib::require(from.m_from.m_address == kLocal && from.m_from.m_port >= 49152 &&
                          from.m_ttl == 64 && from.m_time_us != 0,
                      "the sender is reported");
        // And back, to the port it came from.
        ulib::require(must(ulib::send_to(server, in, size, from.m_from), "answer") == size,
                      "the answer");
        ulib::require(must(ulib::receive(client, in, sizeof(in), 1000), "the answer") == size,
                      "the answer arrives");
    }
    refused(ulib::send_to(client, out, syscall::kMaxDatagram + 1, {kLocal, kUdpPort}),
            Error::kMessageTooLong, "1473 bytes");
    static_cast<void>(must(ulib::send_to(client, out, 100, {kLocal, kUdpPort}), "send"));
    ulib::require(must(ulib::receive(server, in, 10, 1000), "receive") == 10,
                  "a datagram is cut to the buffer");
    refused(ulib::receive(server, in, 10, 0), Error::kTimedOut, "the rest is gone");
    close(server);

    // Nobody listens there now: ICMP port unreachable comes back.
    static_cast<void>(must(ulib::connect(client, {kLocal, kClosedPort}, 0), "UDP connect"));
    static_cast<void>(must(ulib::send(client, out, 4), "send"));
    refused(ulib::receive(client, in, sizeof(in), 1000), Error::kRefused, "a closed UDP port");
    close(client);
    ulib::println("nettest: UDP: datagrams of 0 to 1472 bytes, both ways; limits and refusals");
}

void check_icmp() {
    const Socket icmp = must(ulib::socket(SocketType::kIcmp), "an ICMP socket");
    for (uint16_t i = 1; i <= 3; ++i) {
        const ulib::EchoReply r = must(ulib::ping(icmp, kLocal, i, 500, 1000), "ping 127.0.0.1");
        ulib::require(r.m_intact && r.m_bytes == 508 && r.m_ttl == 64, "the echo is intact");
    }
    out[0] = 0;  // an echo reply, which a program may not forge
    refused(ulib::send_to(icmp, out, 16, {kLocal, 0}), Error::kInvalidArgument, "ICMP type 0");
    refused(ulib::send_to(icmp, out, 4, {kLocal, 0}), Error::kInvalidArgument, "half a header");
    close(icmp);
    ulib::println("nettest: ICMP: echo requests answered, other messages refused");
}

void check_tcp() {
    const Socket listener = must(ulib::socket(SocketType::kTcp), "the listener");
    static_cast<void>(must(ulib::bind(listener, kTcpPort), "bind"));
    static_cast<void>(must(ulib::listen(listener, 2), "listen"));
    refused(ulib::accept(listener, 0), Error::kTimedOut, "nobody connected yet");
    const Socket client = must(ulib::socket(SocketType::kTcp), "the client");
    static_cast<void>(must(ulib::connect(client, {kLocal, kTcpPort}, 2000), "connect"));
    refused(ulib::connect(client, {kLocal, kTcpPort}, 0), Error::kInvalidArgument,
            "a second connect()");
    const Socket server = must(ulib::accept(listener, 2000), "accept");
    refused(ulib::receive(server, in, sizeof(in), 0), Error::kTimedOut, "no data yet");

    // Far more than both buffers hold, one way, then an answer.
    size_t sent = 0;
    size_t received = 0;
    while (received < kBulkBytes) {
        if (sent < kBulkBytes) {
            const size_t left = kBulkBytes - sent;
            const size_t size = left < sizeof(out) ? left : sizeof(out);
            for (size_t i = 0; i < size; ++i) {
                out[i] = pattern(sent + i);
            }
            sent += must(ulib::send(client, out, size), "send");
        }
        const ulib::Result<size_t> got =
            ulib::receive(server, in, sizeof(in), sent < kBulkBytes ? 0 : 5000);
        if (!got.ok() && got.error() == Error::kTimedOut && sent < kBulkBytes) {
            continue;
        }
        const size_t size = must(got, "receive");
        ulib::require(size > 0, "the stream goes on");
        for (size_t i = 0; i < size; ++i) {
            ulib::require(in[i] == pattern(received + i), "the stream is in order and intact");
        }
        received += size;
    }
    ulib::require(received == kBulkBytes, "every byte, once");
    static_cast<void>(must(ulib::send_all(server, "done"), "the answer"));
    ulib::require(must(ulib::receive(client, in, sizeof(in), 2000), "the answer") == 4 &&
                      in[0] == 'd' && in[3] == 'e',
                  "the answer arrives");

    // Closing: what was sent first still arrives, then the end.
    static_cast<void>(must(ulib::send_all(client, "last"), "last bytes"));
    close(client);
    ulib::require(must(ulib::receive(server, in, sizeof(in), 2000), "last bytes") == 4,
                  "data sent before the close arrives");
    ulib::require(must(ulib::receive(server, in, sizeof(in), 2000), "the end") == 0,
                  "then the end of the stream");
    close(server);
    close(listener);

    const Socket nobody = must(ulib::socket(SocketType::kTcp), "a socket");
    refused(ulib::connect(nobody, {kLocal, kClosedPort}, 2000), Error::kRefused,
            "a closed TCP port");
    close(nobody);
    ulib::println("nettest: TCP: connect, accept, %u bytes intact, close; a closed port refuses",
                  kBulkBytes);
}

// The child of check_ownership(): tries its parent's handle, leaves a socket open.
int child(const char* handle) {
    uint64_t parents = 0;
    if (!ulib::parse_unsigned(handle, parents)) {
        return 1;
    }
    refused(ulib::receive(parents, in, sizeof(in), 0), Error::kBadDescriptor,
            "another process's socket");
    refused(ulib::close_socket(parents), Error::kBadDescriptor, "closing another's socket");
    const Socket mine = must(ulib::socket(SocketType::kUdp), "the child's socket");
    static_cast<void>(must(ulib::bind(mine, kChildPort), "the child's port"));
    return kChildHeld;  // without closing it
}

void check_ownership() {
    const Socket socket = must(ulib::socket(SocketType::kUdp), "a socket");
    char digits[24] = {};
    size_t at = sizeof(digits) - 1;
    for (uint64_t value = socket; value != 0; value /= 10) {
        digits[--at] = static_cast<char>('0' + value % 10);
    }
    const char* const arguments[] = {"child", digits + at};
    for (int round = 0; round < 2; ++round) {
        const ulib::ProcessId pid = must(ulib::spawn(ulib::arg(0), arguments), "the child");
        const ulib::ExitStatus status = must(ulib::wait(pid), "its end");
        ulib::require(status.m_code == kChildHeld, "the child found what it should");
    }
    // Its end closed its socket: the port is free.
    static_cast<void>(must(ulib::bind(socket, kChildPort), "the child's port again"));
    close(socket);
    ulib::println("nettest: sockets are private to their process and closed at its end");
}

void check_limits() {
    Socket all[syscall::kMaxSockets] = {};
    for (Socket& one : all) {
        one = must(ulib::socket(SocketType::kTcp), "a socket within the limit");
    }
    refused(ulib::socket(SocketType::kTcp), Error::kTooManyFiles, "one socket too many");
    for (const Socket one : all) {
        close(one);
    }
    for (uint32_t i = 0; i < kRounds; ++i) {
        const Socket socket = must(ulib::socket(i % 2 == 0 ? SocketType::kTcp : SocketType::kUdp),
                                   "a socket, again and again");
        static_cast<void>(must(ulib::bind(socket, 0), "any port"));
        close(socket);
    }
    ulib::println("nettest: %u sockets at once, one more refused; %u more, one after another",
                  syscall::kMaxSockets, kRounds);
}

}  // namespace

int main() {
    if (ulib::argc() == 3 && lib::StringView{ulib::arg(1)} == "child") {
        return child(ulib::arg(2));
    }
    check_refusals();
    check_names();
    check_udp();
    check_icmp();
    check_tcp();
    check_ownership();
    check_limits();
    ulib::println("nettest: all checks passed");
    return 0;
}
