// echod (ROADMAP 12.10): an echo server. Sends back what it gets, over TCP (one
// connection at a time, the others wait in the listen queue) or, with -u, UDP.
//
//     echod [-u] <port> [count]
//
// Ends after `count` connections or datagrams (default: goes on until Ctrl+C).

#include "user/ulib.hpp"

using namespace valk;

namespace {

constinit char buffer[4096] = {};

int failed(const char* what, ulib::Error error) {
    ulib::println("echod: %s: %s", what, ulib::error_name(error));
    return 1;
}

// One connection to its end.
void serve(ulib::Socket client) {
    size_t total = 0;
    for (;;) {
        const ulib::Result<size_t> got =
            ulib::receive(client, buffer, sizeof(buffer), ulib::kWaitForever);
        if (!got.ok()) {
            ulib::println("echod: receive: %s", ulib::error_name(got.error()));
            break;
        }
        if (got.value() == 0) {
            break;
        }
        total += got.value();
        if (const auto sent = ulib::send_all(client, buffer, got.value()); !sent.ok()) {
            ulib::println("echod: send: %s", ulib::error_name(sent.error()));
            break;
        }
    }
    ulib::println("echod: connection closed, %u bytes echoed", total);
}

}  // namespace

int main() {
    int at = 1;
    const bool udp = at < ulib::argc() && lib::StringView{ulib::arg(at)} == "-u";
    at += udp ? 1 : 0;
    uint64_t port = 0;
    uint64_t count = ~uint64_t{0};
    if (at >= ulib::argc() || !ulib::parse_unsigned(ulib::arg(at), port) || port == 0 ||
        port > 65535 ||
        (at + 1 < ulib::argc() && !ulib::parse_unsigned(ulib::arg(at + 1), count))) {
        ulib::println("usage: echod [-u] <port> [count]");
        return 2;
    }
    const auto opened = ulib::socket(udp ? ulib::SocketType::kUdp : ulib::SocketType::kTcp);
    if (!opened.ok()) {
        return failed("socket", opened.error());
    }
    const ulib::Socket socket = opened.value();
    if (const auto bound = ulib::bind(socket, static_cast<uint16_t>(port)); !bound.ok()) {
        return failed("bind", bound.error());
    }
    if (!udp) {
        if (const auto listening = ulib::listen(socket); !listening.ok()) {
            return failed("listen", listening.error());
        }
    }
    ulib::println("echod: %s port %u", udp ? "UDP" : "TCP", port);
    for (uint64_t served = 0; served < count; ++served) {
        if (udp) {
            ulib::Sender from;
            const auto got = ulib::receive_from(socket, buffer, sizeof(buffer),
                                                ulib::kWaitForever, from);
            if (!got.ok()) {
                return failed("receive", got.error());
            }
            ulib::println("echod: %u bytes from %s port %u", got.value(),
                          lib::format_ipv4(from.m_from.m_address).view(), from.m_from.m_port);
            if (const auto sent = ulib::send_to(socket, buffer, got.value(), from.m_from);
                !sent.ok()) {
                return failed("send", sent.error());
            }
            continue;
        }
        const auto client = ulib::accept(socket, ulib::kWaitForever);
        if (!client.ok()) {
            return failed("accept", client.error());
        }
        ulib::println("echod: connection %u accepted", served + 1);
        serve(client.value());
        static_cast<void>(ulib::close_socket(client.value()));
    }
    return 0;
}
