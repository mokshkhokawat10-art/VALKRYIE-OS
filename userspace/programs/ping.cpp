// ping (ROADMAP 12.10): ICMP echo requests to a host, their round-trip times and a
// summary, through an ICMP socket.
//
//     ping [-c count] [-s bytes] [-w milliseconds] <host or address>
//
// Exit status 0 if a reply came, 1 if none, 2 for a usage error or an unknown host.

#include "user/ulib.hpp"

using namespace valk;

namespace {

constexpr uint64_t kResolveMs = 6000;
constexpr uint64_t kIntervalMs = 1000;

int usage() {
    ulib::println("usage: ping [-c count] [-s bytes] [-w milliseconds] <host>");
    return 2;
}

// Lets a second pass between requests; there is no sleep call, poll_key() waits
// and lets q or Escape end the run. In the background it has no keyboard: yield.
[[nodiscard]] bool pause(uint64_t ms) {
    const uint64_t until = ulib::uptime_ms() + ms;
    while (ulib::uptime_ms() < until) {
        ulib::Key key;
        const ulib::Result<bool> pressed = ulib::poll_key(until - ulib::uptime_ms(), key);
        if (!pressed.ok()) {
            ulib::yield();
        } else if (pressed.value() && (key.is('q') || key.m_code == ulib::KeyCode::kEscape)) {
            return false;
        }
    }
    return true;
}

}  // namespace

int main() {
    uint64_t count = 4;
    uint64_t bytes = 56;
    uint64_t timeout = 1000;
    const char* host = nullptr;
    for (int i = 1; i < ulib::argc(); ++i) {
        const lib::StringView word{ulib::arg(i)};
        uint64_t* const option = word == "-c"   ? &count
                                 : word == "-s" ? &bytes
                                 : word == "-w" ? &timeout
                                                : nullptr;
        if (option != nullptr) {
            if (++i >= ulib::argc() || !ulib::parse_unsigned(ulib::arg(i), *option)) {
                return usage();
            }
        } else if (host != nullptr || word.empty() || word[0] == '-') {
            return usage();
        } else {
            host = ulib::arg(i);
        }
    }
    if (host == nullptr || count == 0 || count > 1000 || bytes > ulib::kMaxPingPayload ||
        timeout == 0 || timeout > 60'000) {
        return usage();
    }
    const ulib::Result<uint32_t> address = ulib::resolve_one(host, kResolveMs);
    if (!address.ok()) {
        ulib::println("ping: %s: %s", host, ulib::error_name(address.error()));
        return 2;
    }
    const ulib::Result<ulib::Socket> socket = ulib::socket(ulib::SocketType::kIcmp);
    if (!socket.ok()) {
        ulib::println("ping: no ICMP socket: %s", ulib::error_name(socket.error()));
        return 2;
    }
    const lib::Ipv4Text text = lib::format_ipv4(address.value());
    ulib::println("PING %s (%s): %u data bytes", host, text.view(), bytes);
    uint64_t sent = 0;
    uint64_t received = 0;
    uint64_t least = ~uint64_t{0};
    uint64_t most = 0;
    uint64_t sum = 0;
    for (uint64_t i = 1; i <= count; ++i) {
        const uint64_t started = ulib::uptime_ms();
        ++sent;
        const ulib::Result<ulib::EchoReply> reply =
            ulib::ping(socket.value(), address.value(), static_cast<uint16_t>(i), bytes, timeout);
        if (reply.ok()) {
            const ulib::EchoReply& r = reply.value();
            ++received;
            sum += r.m_rtt_us;
            least = r.m_rtt_us < least ? r.m_rtt_us : least;
            most = r.m_rtt_us > most ? r.m_rtt_us : most;
            ulib::println("%u bytes from %s: icmp_seq=%u ttl=%u time=%u.%03u ms%s", r.m_bytes,
                          text.view(), i, r.m_ttl, r.m_rtt_us / 1000, r.m_rtt_us % 1000,
                          r.m_intact ? "" : " (DATA CHANGED)");
        } else {
            ulib::println("icmp_seq=%u: %s", i, ulib::error_name(reply.error()));
            if (reply.error() == ulib::Error::kUnreachable) {
                break;
            }
        }
        const uint64_t took = ulib::uptime_ms() - started;
        if (i < count && took < kIntervalMs && !pause(kIntervalMs - took)) {
            break;
        }
    }
    ulib::println("--- %s: %u sent, %u received, %u%% lost ---", host, sent, received,
                  (sent - received) * 100 / sent);
    if (received > 0) {
        const uint64_t average = sum / received;
        ulib::println("round trip min/avg/max = %u.%03u/%u.%03u/%u.%03u ms", least / 1000,
                      least % 1000, average / 1000, average % 1000, most / 1000, most % 1000);
    }
    return received > 0 ? 0 : 1;
}
