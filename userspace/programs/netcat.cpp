// netcat (ROADMAP 12.10): one TCP connection or UDP exchange. Sends its text (or,
// with -, its standard input) and prints what comes back.
//
//     netcat [-u] [-w seconds] <host> <port> [text]...
//     cat file | netcat <host> <port> -
//
// TCP: prints until the peer closes, or nothing came for the wait (3 s). UDP: one
// datagram, then the answers within the wait. Exit status 0; 1 if the connection
// or the exchange failed; 2 for a usage error.

#include "user/ulib.hpp"

using namespace valk;

namespace {

constexpr uint64_t kConnectMs = 5000;

constinit char buffer[2048] = {};

int usage() {
    ulib::println("usage: netcat [-u] [-w seconds] <host> <port> [text | -]...");
    return 2;
}

int failed(const char* what, ulib::Error error) {
    ulib::println("netcat: %s: %s", what, ulib::error_name(error));
    return 1;
}

[[nodiscard]] ulib::Result<ulib::Done> put(ulib::Socket socket, bool udp, lib::StringView text) {
    if (!udp) {
        return ulib::send_all(socket, text);
    }
    const ulib::Result<size_t> sent = ulib::send(socket, text.data(), text.size());
    if (!sent.ok()) {
        return sent.error();
    }
    return ulib::Done{};
}

}  // namespace

int main() {
    bool udp = false;
    uint64_t wait_s = 3;
    int at = 1;
    for (; at < ulib::argc(); ++at) {
        const lib::StringView word{ulib::arg(at)};
        if (word == "-u") {
            udp = true;
        } else if (word == "-w") {
            if (++at >= ulib::argc() || !ulib::parse_unsigned(ulib::arg(at), wait_s)) {
                return usage();
            }
        } else {
            break;
        }
    }
    uint64_t port = 0;
    if (ulib::argc() - at < 2 || !ulib::parse_unsigned(ulib::arg(at + 1), port) || port == 0 ||
        port > 65535 || wait_s == 0 || wait_s > 3600) {
        return usage();
    }
    const char* const host = ulib::arg(at);
    const ulib::Result<uint32_t> address = ulib::resolve_one(host, 6000);
    if (!address.ok()) {
        return failed(host, address.error());
    }
    const ulib::Result<ulib::Socket> opened =
        ulib::socket(udp ? ulib::SocketType::kUdp : ulib::SocketType::kTcp);
    if (!opened.ok()) {
        return failed("socket", opened.error());
    }
    const ulib::Socket socket = opened.value();
    const ulib::Endpoint to{address.value(), static_cast<uint16_t>(port)};
    if (const auto connected = ulib::connect(socket, to, kConnectMs); !connected.ok()) {
        return failed(host, connected.error());
    }
    if (!udp) {
        ulib::println("netcat: connected to %s port %u", lib::format_ipv4(to.m_address).view(),
                      port);
    }
    at += 2;
    if (at < ulib::argc() && lib::StringView{ulib::arg(at)} == "-") {
        for (;;) {
            const ulib::Result<size_t> got =
                ulib::read(syscall::kChannelInput, buffer, udp ? 1024 : sizeof(buffer));
            if (!got.ok()) {
                return failed("standard input", got.error());
            }
            if (got.value() == 0) {
                break;
            }
            if (const auto sent = put(socket, udp, {buffer, got.value()}); !sent.ok()) {
                return failed("send", sent.error());
            }
        }
    } else if (at < ulib::argc()) {
        size_t size = 0;
        for (int i = at; i < ulib::argc(); ++i) {
            for (const char c : lib::StringView{ulib::arg(i)}) {
                if (size + 1 < sizeof(buffer)) {
                    buffer[size++] = c;
                }
            }
            if (size + 1 < sizeof(buffer)) {
                buffer[size++] = i + 1 < ulib::argc() ? ' ' : '\n';
            }
        }
        if (const auto sent = put(socket, udp, {buffer, size}); !sent.ok()) {
            return failed("send", sent.error());
        }
    }
    size_t total = 0;
    for (;;) {
        const ulib::Result<size_t> got =
            ulib::receive(socket, buffer, sizeof(buffer), wait_s * 1000);
        if (!got.ok()) {
            if (got.error() == ulib::Error::kTimedOut) {
                break;
            }
            return failed("receive", got.error());
        }
        if (got.value() == 0 && !udp) {
            ulib::println("netcat: closed by the peer after %u bytes", total);
            break;
        }
        total += got.value();
        if (!ulib::write(lib::StringView{buffer, got.value()}).ok()) {
            return 1;
        }
    }
    static_cast<void>(ulib::close_socket(socket));
    if (udp && total == 0) {
        ulib::println("netcat: no answer in %u s", wait_s);
        return 1;
    }
    return 0;
}
