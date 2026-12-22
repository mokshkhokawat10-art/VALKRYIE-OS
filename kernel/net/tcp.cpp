// TCP (ROADMAP 12.8; RFC 793 and 9293, the parts a small stack needs):
// connection establishment both ways (connect, listen and accept), sequence
// numbers and acknowledgments, retransmission, flow control, and the close.
//
// - Send: data waits in the socket's 16 KiB send buffer from the first
//   unacknowledged byte on. tcp_output() sends what the peer's window and the
//   congestion window allow, in segments of the peer's MSS (at most 1460). The
//   congestion window starts at about three segments and grows by one segment
//   per acknowledgment (slow start, no congestion avoidance or fast
//   retransmit); a timeout shrinks it to one segment.
// - Retransmission: one timer per connection. When it expires, everything from
//   the first unacknowledged byte is sent again (go-back-N), the timeout doubles
//   (1 s at first, 60 s at most) and, after 8 tries (5 for a SYN), the
//   connection is aborted with kTimedOut. The timeout follows the measured round
//   trip (RFC 6298: SRTT, RTTVAR; Karn: no sample from a retransmission).
//   After a timeout SND.NXT goes back, but SND.MAX remembers what was ever sent,
//   so a late acknowledgment of it still counts.
// - A closed window: with data waiting and nothing in flight the same timer sends
//   one byte as a probe, so a lost window update cannot hang the connection; the
//   tries start again at each answer with a zero window.
// - Receive: in order only. A segment that starts beyond the next expected byte
//   is not kept: a duplicate acknowledgment asks for the missing data. The
//   window advertised is the free room in the 16 KiB receive buffer; when the
//   application frees room, a window update goes out. Every segment with data is
//   acknowledged at once (no delayed ACKs).
// - Close: FIN after the queued data. TIME_WAIT lasts kTimeWaitMs (10 s, not 2
//   MSL); an orphan in FIN_WAIT_2 is dropped after kFinWait2Ms.
// - No urgent data, window scaling, SACK or timestamps. Initial sequence
//   numbers come from the clock and a counter (not unpredictable).

#include <stddef.h>
#include <stdint.h>

#include "net/net.hpp"
#include "net/wire.hpp"
#include "net_internal.hpp"

namespace valk::net {

namespace {

using namespace internal;

constexpr uint64_t kInitialRtoMs = 1000;
constexpr uint64_t kMinRtoMs = 200;
constexpr uint64_t kMaxRtoMs = 60'000;
constexpr uint32_t kMaxRetries = 8;
constexpr uint32_t kMaxSynRetries = 5;
constexpr uint64_t kTimeWaitMs = 10'000;
constexpr uint64_t kFinWait2Ms = 60'000;
constexpr uint16_t kDefaultMss = 536;  // RFC 9293 3.7.1, without the option

constinit uint32_t isn_counter = 0;

[[nodiscard]] uint32_t new_isn() {
    isn_counter += 64'000;
    return static_cast<uint32_t>(time_us() * 4) + isn_counter;
}

[[nodiscard]] uint32_t window_of(const Socket& s) {
    const uint32_t room = s.m_tcb.m_receive.room();
    return room < 0xFFFF ? room : 0xFFFF;
}

[[nodiscard]] uint32_t initial_cwnd(uint16_t mss) {
    // RFC 3390: min(4 MSS, max(2 MSS, 4380 bytes)).
    const uint32_t two = 2u * mss;
    const uint32_t upper = two > 4380 ? two : 4380;
    return 4u * mss < upper ? 4u * mss : upper;
}

[[nodiscard]] bool synchronized(TcpState state) {
    return state != TcpState::kClosed && state != TcpState::kListen &&
           state != TcpState::kSynSent;
}

void arm_timer(Tcb& t) {
    if (t.m_retransmit_at == 0) {
        t.m_retransmit_at = now_ms() + t.m_rto_ms;
    }
}

void note_sent(Tcb& t) {
    if (wire::seq_lt(t.m_snd_max, t.m_snd_nxt)) {
        t.m_snd_max = t.m_snd_nxt;
    }
}

// One segment of the connection: `length` bytes of the send buffer from
// `offset` (none for a pure SYN, FIN or ACK).
void send_segment(Socket& s, uint8_t flags, uint32_t sequence, uint32_t offset, uint32_t length,
                  bool with_mss) {
    Packet* p = packet_alloc();
    if (p == nullptr) {
        return;  // the retransmission timer brings it again
    }
    p->prepare_output();
    Tcb& t = s.m_tcb;
    if (length > 0) {
        t.m_send.peek(offset, p->bytes(), length);
        p->m_size = length;
    }
    const size_t header = with_mss ? wire::kTcpHeader + 4 : wire::kTcpHeader;
    if (!p->push(header)) {
        packet_free(p);
        return;
    }
    wire::TcpHeader h;
    h.m_source_port = s.m_local_port;
    h.m_destination_port = s.m_remote.m_port;
    h.m_sequence = sequence;
    h.m_acknowledgment = (flags & wire::kTcpAck) != 0 ? t.m_rcv_nxt : 0;
    h.m_flags = flags;
    h.m_window = static_cast<uint16_t>(window_of(s));
    h.m_mss = with_mss ? kTcpMss : 0;
    wire::build_tcp(p->bytes(), h);
    const auto size = static_cast<uint16_t>(p->m_size);
    const uint32_t pseudo = wire::pseudo_sum(s.m_local_address, s.m_remote.m_address,
                                             wire::kProtocolTcp, size);
    wire::store16(p->bytes() + 16, wire::finish(wire::sum(p->bytes(), size, pseudo)));
    t.m_advertised = h.m_window;
    ++counters.m_tcp_out;
    static_cast<void>(ip_output(p, s.m_local_address, s.m_remote.m_address, wire::kProtocolTcp));
}

void send_ack(Socket& s) {
    send_segment(s, wire::kTcpAck, s.m_tcb.m_snd_nxt, 0, 0, false);
}

// A reset for a segment that has no connection (RFC 9293 3.10.7.1).
void send_reset(const wire::Ipv4Header& ip, const wire::TcpHeader& h, uint32_t segment_length) {
    if ((h.m_flags & wire::kTcpRst) != 0) {
        return;
    }
    Packet* p = packet_alloc();
    if (p == nullptr) {
        return;
    }
    p->prepare_output();
    if (!p->push(wire::kTcpHeader)) {
        packet_free(p);
        return;
    }
    wire::TcpHeader r;
    r.m_source_port = h.m_destination_port;
    r.m_destination_port = h.m_source_port;
    if ((h.m_flags & wire::kTcpAck) != 0) {
        r.m_sequence = h.m_acknowledgment;
        r.m_flags = wire::kTcpRst;
    } else {
        r.m_sequence = 0;
        r.m_acknowledgment = h.m_sequence + segment_length;
        r.m_flags = wire::kTcpRst | wire::kTcpAck;
    }
    wire::build_tcp(p->bytes(), r);
    const uint32_t pseudo = wire::pseudo_sum(ip.m_destination, ip.m_source, wire::kProtocolTcp,
                                             static_cast<uint16_t>(wire::kTcpHeader));
    wire::store16(p->bytes() + 16, wire::finish(wire::sum(p->bytes(), wire::kTcpHeader, pseudo)));
    ++counters.m_tcp_resets_sent;
    ++counters.m_tcp_out;
    static_cast<void>(ip_output(p, ip.m_destination, ip.m_source, wire::kProtocolTcp));
}

void enter_closed(Socket& s, Status reason) {
    Tcb& t = s.m_tcb;
    t.m_state = TcpState::kClosed;
    t.m_retransmit_at = 0;
    if (reason != Status::kOk && s.m_error == Status::kOk) {
        s.m_error = reason;
    }
    socket_wake(s);
    if (s.m_orphan) {
        socket_release(s);
    }
}

void enter_time_wait(Socket& s) {
    s.m_tcb.m_state = TcpState::kTimeWait;
    s.m_tcb.m_retransmit_at = 0;
    s.m_tcb.m_deadline = now_ms() + kTimeWaitMs;
    socket_wake(s);
}

void rtt_sample(Tcb& t, uint64_t sample_us) {
    // RFC 6298 2.2-2.3: alpha 1/8, beta 1/4, RTO = SRTT + 4 RTTVAR.
    if (t.m_srtt_us == 0) {
        t.m_srtt_us = sample_us;
        t.m_rttvar_us = sample_us / 2;
    } else {
        const uint64_t delta = sample_us > t.m_srtt_us ? sample_us - t.m_srtt_us
                                                       : t.m_srtt_us - sample_us;
        t.m_rttvar_us = (3 * t.m_rttvar_us + delta) / 4;
        t.m_srtt_us = (7 * t.m_srtt_us + sample_us) / 8;
    }
    uint64_t rto = (t.m_srtt_us + 4 * t.m_rttvar_us) / 1000;
    rto = rto < kMinRtoMs ? kMinRtoMs : rto > kMaxRtoMs ? kMaxRtoMs : rto;
    t.m_rto_ms = rto;
}

// The segment opens a connection on listener `l`: a new socket in
// SYN_RECEIVED, its SYN-ACK sent. Accept() hands it over once established.
void passive_open(Socket& l, const wire::Ipv4Header& ip, const wire::TcpHeader& h) {
    uint32_t pending = 0;
    for (const Socket& c : sockets) {
        if (c.m_used && c.m_listener == l.m_id) {
            ++pending;
        }
    }
    if (pending >= l.m_backlog) {
        return;  // the peer tries again
    }
    Socket* c = socket_alloc(SocketType::kTcp, l.m_owner);
    if (c == nullptr) {
        return;
    }
    c->m_local_port = l.m_local_port;
    c->m_local_address = ip.m_destination;
    c->m_remote = Endpoint{ip.m_source, h.m_source_port};
    c->m_connected = true;
    c->m_listener = l.m_id;
    Tcb& t = c->m_tcb;
    t.m_irs = h.m_sequence;
    t.m_rcv_nxt = h.m_sequence + 1;
    t.m_iss = new_isn();
    t.m_snd_una = t.m_iss;
    t.m_snd_nxt = t.m_iss + 1;
    t.m_snd_max = t.m_snd_nxt;
    t.m_buf_seq = t.m_iss + 1;
    t.m_snd_wnd = h.m_window;
    t.m_snd_wl1 = h.m_sequence;
    t.m_snd_wl2 = 0;
    t.m_mss = h.m_mss != 0 ? (h.m_mss < kTcpMss ? h.m_mss : kTcpMss) : kDefaultMss;
    t.m_cwnd = initial_cwnd(t.m_mss);
    t.m_rto_ms = kInitialRtoMs;
    t.m_state = TcpState::kSynReceived;
    send_segment(*c, wire::kTcpSyn | wire::kTcpAck, t.m_iss, 0, 0, true);
    arm_timer(t);
}

void syn_sent(Socket& s, const wire::Ipv4Header& ip, const wire::TcpHeader& h,
              uint32_t segment_length) {
    Tcb& t = s.m_tcb;
    bool ack_ok = false;
    if ((h.m_flags & wire::kTcpAck) != 0) {
        if (wire::seq_le(h.m_acknowledgment, t.m_iss) ||
            wire::seq_lt(t.m_snd_nxt, h.m_acknowledgment)) {
            send_reset(ip, h, segment_length);
            return;
        }
        ack_ok = true;
    }
    if ((h.m_flags & wire::kTcpRst) != 0) {
        if (ack_ok) {
            enter_closed(s, Status::kRefused);
        }
        return;
    }
    if ((h.m_flags & wire::kTcpSyn) == 0) {
        return;
    }
    t.m_irs = h.m_sequence;
    t.m_rcv_nxt = h.m_sequence + 1;
    t.m_mss = h.m_mss != 0 ? (h.m_mss < kTcpMss ? h.m_mss : kTcpMss) : kDefaultMss;
    t.m_snd_wnd = h.m_window;
    t.m_snd_wl1 = h.m_sequence;
    t.m_snd_wl2 = h.m_acknowledgment;
    if (ack_ok) {
        t.m_snd_una = h.m_acknowledgment;
        t.m_state = TcpState::kEstablished;
        t.m_retransmit_at = 0;
        t.m_retries = 0;
        t.m_cwnd = initial_cwnd(t.m_mss);
        ++counters.m_tcp_connects;
        send_ack(s);
        socket_wake(s);
        tcp_output(s);
    } else {
        t.m_state = TcpState::kSynReceived;  // a simultaneous open
        send_segment(s, wire::kTcpSyn | wire::kTcpAck, t.m_iss, 0, 0, true);
    }
}

// RFC 9293 3.10.7.4: a segment for a synchronized connection (or SYN_RECEIVED).
void segment_arrives(Socket& s, const wire::Ipv4Header& ip, const wire::TcpHeader& h,
                     const uint8_t* payload, uint32_t length) {
    Tcb& t = s.m_tcb;
    uint8_t flags = h.m_flags;
    uint32_t seq = h.m_sequence;
    const uint32_t segment_length = length + ((flags & wire::kTcpSyn) != 0 ? 1 : 0) +
                                    ((flags & wire::kTcpFin) != 0 ? 1 : 0);

    // 1. Acceptable? Anything overlapping [RCV.NXT, RCV.NXT + RCV.WND).
    const uint32_t window = window_of(s);
    bool acceptable = false;
    if (segment_length == 0) {
        acceptable = window == 0 ? seq == t.m_rcv_nxt
                                 : wire::seq_le(t.m_rcv_nxt, seq) &&
                                       wire::seq_lt(seq, t.m_rcv_nxt + window);
    } else if (window != 0) {
        const uint32_t last = seq + segment_length - 1;
        acceptable = (wire::seq_le(t.m_rcv_nxt, seq) && wire::seq_lt(seq, t.m_rcv_nxt + window)) ||
                     (wire::seq_le(t.m_rcv_nxt, last) && wire::seq_lt(last, t.m_rcv_nxt + window));
    }
    // A FIN or data we have already got (a lost ACK): acknowledge again.
    if (!acceptable) {
        if ((flags & wire::kTcpRst) == 0) {
            send_ack(s);
        }
        return;
    }
    // Trim what we have already: an old SYN, old bytes.
    if (wire::seq_lt(seq, t.m_rcv_nxt)) {
        uint32_t skip = t.m_rcv_nxt - seq;
        if ((flags & wire::kTcpSyn) != 0) {
            flags = static_cast<uint8_t>(flags & ~wire::kTcpSyn);
            --skip;
            ++seq;
        }
        const uint32_t cut = skip < length ? skip : length;
        payload += cut;
        length -= cut;
        seq += cut;
    }
    const bool in_order = seq == t.m_rcv_nxt;

    // 2. RST.
    if ((flags & wire::kTcpRst) != 0) {
        if (!in_order) {
            send_ack(s);  // RFC 5961: a challenge, not a reset
            return;
        }
        if (t.m_state == TcpState::kSynReceived && s.m_listener != kNoSocket) {
            s.m_orphan = true;  // a passive open nobody accepted
        }
        enter_closed(s, Status::kReset);
        return;
    }
    // 3. SYN in a synchronized connection.
    if ((flags & wire::kTcpSyn) != 0) {
        if (t.m_state == TcpState::kSynReceived && h.m_sequence == t.m_irs) {
            send_segment(s, wire::kTcpSyn | wire::kTcpAck, t.m_iss, 0, 0, true);  // ours was lost
        } else {
            send_ack(s);
        }
        return;
    }
    // 4. ACK.
    if ((flags & wire::kTcpAck) == 0) {
        return;
    }
    const uint32_t ack = h.m_acknowledgment;
    if (t.m_state == TcpState::kSynReceived) {
        if (!(wire::seq_lt(t.m_snd_una, ack) && wire::seq_le(ack, t.m_snd_nxt))) {
            send_reset(ip, h, segment_length);
            return;
        }
        t.m_state = TcpState::kEstablished;
        t.m_snd_wnd = h.m_window;
        t.m_snd_wl1 = seq;
        t.m_snd_wl2 = ack;
        if (s.m_listener != kNoSocket) {
            s.m_acceptable = true;
            ++counters.m_tcp_accepts;
            if (Socket* l = find_socket(s.m_listener)) {
                socket_wake(*l);
            }
        }
    }
    if (wire::seq_lt(t.m_snd_max, ack)) {
        send_ack(s);  // acknowledges what was never sent
        return;
    }
    if (wire::seq_lt(t.m_snd_nxt, ack)) {
        // Sent before a timeout moved SND.NXT back, and it did arrive: go on from
        // there. The FIN is the one number past the data.
        t.m_snd_nxt = ack;
        const uint32_t data_end = t.m_buf_seq + t.m_send.m_size;
        if (t.m_close_queued && ack == data_end + 1) {
            t.m_fin_seq = data_end;
            t.m_fin_sent = true;
        }
    }
    if (wire::seq_lt(t.m_snd_una, ack)) {
        const uint32_t data_end = t.m_buf_seq + t.m_send.m_size;
        const uint32_t acked_data = wire::seq_lt(data_end, ack) ? data_end : ack;
        if (wire::seq_lt(t.m_buf_seq, acked_data)) {
            t.m_send.drop(acked_data - t.m_buf_seq);
            t.m_buf_seq = acked_data;
        }
        t.m_snd_una = ack;
        if (t.m_timing && wire::seq_le(t.m_timed_seq, ack)) {
            const uint64_t now_us = time_us();
            rtt_sample(t, now_us > t.m_timed_at_us ? now_us - t.m_timed_at_us : 0);
            t.m_timing = false;
        }
        t.m_retries = 0;
        const uint32_t cap = 2 * kTcpBufferBytes;
        t.m_cwnd = t.m_cwnd + t.m_mss < cap ? t.m_cwnd + t.m_mss : cap;
        t.m_retransmit_at = t.m_snd_una == t.m_snd_nxt ? 0 : now_ms() + t.m_rto_ms;
        socket_wake(s);
    }
    if (wire::seq_lt(t.m_snd_wl1, seq) ||
        (t.m_snd_wl1 == seq && wire::seq_le(t.m_snd_wl2, ack))) {
        t.m_snd_wnd = h.m_window;
        t.m_snd_wl1 = seq;
        t.m_snd_wl2 = ack;
    }
    if (t.m_snd_wnd == 0) {
        t.m_retries = 0;  // a closed window is not a lost connection: probe on
    }
    const bool fin_acked = t.m_fin_sent && wire::seq_lt(t.m_fin_seq, t.m_snd_una);
    switch (t.m_state) {
    case TcpState::kFinWait1:
        if (fin_acked) {
            t.m_state = TcpState::kFinWait2;
            t.m_deadline = now_ms() + kFinWait2Ms;
        }
        break;
    case TcpState::kClosing:
        if (fin_acked) {
            enter_time_wait(s);
        }
        break;
    case TcpState::kLastAck:
        if (fin_acked) {
            enter_closed(s, Status::kOk);
            return;
        }
        break;
    case TcpState::kTimeWait:
        if ((flags & wire::kTcpFin) != 0) {
            send_ack(s);  // the peer's FIN again: our ACK was lost
            t.m_deadline = now_ms() + kTimeWaitMs;
        }
        return;
    default:
        break;
    }

    // 5. Data, in order only.
    bool need_ack = false;
    uint32_t taken = 0;
    const bool receiving = t.m_state == TcpState::kEstablished ||
                           t.m_state == TcpState::kFinWait1 || t.m_state == TcpState::kFinWait2;
    if (length > 0) {
        need_ack = true;
        if (in_order && receiving) {
            taken = s.m_orphan ? length : t.m_receive.append(payload, length);
            t.m_rcv_nxt += taken;
            if (taken > 0) {
                socket_wake(s);
            }
        }
    }
    // 6. FIN, once everything before it is here.
    if ((flags & wire::kTcpFin) != 0 && in_order && taken == length) {
        t.m_rcv_nxt += 1;
        t.m_peer_fin = true;
        need_ack = true;
        switch (t.m_state) {
        case TcpState::kSynReceived:
        case TcpState::kEstablished:
            t.m_state = TcpState::kCloseWait;
            break;
        case TcpState::kFinWait1:
            if (fin_acked) {
                enter_time_wait(s);
            } else {
                t.m_state = TcpState::kClosing;
            }
            break;
        case TcpState::kFinWait2:
            enter_time_wait(s);
            break;
        default:
            break;
        }
        socket_wake(s);
    }
    if (need_ack) {
        send_ack(s);
    }
    tcp_output(s);
}

}  // namespace

namespace internal {

Status tcp_connect(Socket& s, Endpoint to) {
    const uint32_t source = source_for(to.m_address);
    if (source == 0) {
        ++counters.m_ip_no_route;
        return Status::kUnreachable;
    }
    if (s.m_local_port == 0) {
        s.m_local_port = ephemeral_port(SocketType::kTcp);
        if (s.m_local_port == 0) {
            return Status::kAddressInUse;
        }
    }
    s.m_remote = to;
    s.m_connected = true;
    s.m_local_address = source;
    s.m_error = Status::kOk;
    Tcb& t = s.m_tcb;
    t.m_iss = new_isn();
    t.m_snd_una = t.m_iss;
    t.m_snd_nxt = t.m_iss + 1;
    t.m_snd_max = t.m_snd_nxt;
    t.m_buf_seq = t.m_iss + 1;
    t.m_mss = kDefaultMss;
    t.m_cwnd = initial_cwnd(kDefaultMss);
    t.m_rto_ms = kInitialRtoMs;
    t.m_retries = 0;
    t.m_state = TcpState::kSynSent;
    send_segment(s, wire::kTcpSyn, t.m_iss, 0, 0, true);
    arm_timer(t);
    return Status::kOk;
}

void tcp_output(Socket& s) {
    Tcb& t = s.m_tcb;
    if (t.m_state != TcpState::kEstablished && t.m_state != TcpState::kCloseWait &&
        t.m_state != TcpState::kFinWait1 && t.m_state != TcpState::kClosing &&
        t.m_state != TcpState::kLastAck) {
        return;
    }
    const uint32_t window = t.m_snd_wnd < t.m_cwnd ? t.m_snd_wnd : t.m_cwnd;
    for (int segments = 0; segments < 64 && !t.m_fin_sent; ++segments) {
        const uint32_t sent = t.m_snd_nxt - t.m_buf_seq;
        const uint32_t unsent = t.m_send.m_size > sent ? t.m_send.m_size - sent : 0;
        const uint32_t in_flight = t.m_snd_nxt - t.m_snd_una;
        const uint32_t usable = window > in_flight ? window - in_flight : 0;
        if (unsent > 0 && usable > 0) {
            uint32_t n = unsent < usable ? unsent : usable;
            n = n < t.m_mss ? n : t.m_mss;
            const uint8_t flags = static_cast<uint8_t>(wire::kTcpAck | (n == unsent ? wire::kTcpPsh : 0));
            send_segment(s, flags, t.m_snd_nxt, sent, n, false);
            if (!t.m_timing) {
                t.m_timing = true;
                t.m_timed_seq = t.m_snd_nxt + n;
                t.m_timed_at_us = time_us();
            }
            t.m_snd_nxt += n;
            note_sent(t);
            arm_timer(t);
            continue;
        }
        if (unsent > 0 && in_flight == 0) {
            arm_timer(t);  // a closed window: its update may be lost, so probe it (tcp_tick)
        }
        if (unsent == 0 && t.m_close_queued) {
            t.m_fin_seq = t.m_snd_nxt;
            send_segment(s, wire::kTcpFin | wire::kTcpAck, t.m_snd_nxt, 0, 0, false);
            t.m_fin_sent = true;
            t.m_snd_nxt += 1;
            note_sent(t);
            arm_timer(t);
            if (t.m_state == TcpState::kEstablished) {
                t.m_state = TcpState::kFinWait1;
            } else if (t.m_state == TcpState::kCloseWait) {
                t.m_state = TcpState::kLastAck;
            }
        }
        break;
    }
}

void tcp_after_read(Socket& s) {
    const Tcb& t = s.m_tcb;
    if (t.m_state != TcpState::kEstablished && t.m_state != TcpState::kFinWait1 &&
        t.m_state != TcpState::kFinWait2) {
        return;
    }
    const uint32_t window = window_of(s);
    // Tell the peer once the window has grown by two segments, or opened from
    // (nearly) closed, so that a sender stopped by a full buffer goes on.
    if (window >= t.m_advertised + 2u * t.m_mss || (t.m_advertised < t.m_mss && window >= t.m_mss)) {
        send_ack(s);
    }
}

void tcp_close(Socket& s) {
    s.m_orphan = true;
    Tcb& t = s.m_tcb;
    switch (t.m_state) {
    case TcpState::kClosed:
    case TcpState::kListen:
    case TcpState::kSynSent:
        socket_release(s);
        return;
    case TcpState::kSynReceived:
    case TcpState::kEstablished:
    case TcpState::kCloseWait:
        t.m_close_queued = true;
        if (t.m_state != TcpState::kSynReceived) {
            tcp_output(s);
        }
        return;
    default:
        return;  // closing already; it finishes on its own
    }
}

void tcp_abort(Socket& s, Status reason) {
    Tcb& t = s.m_tcb;
    if (synchronized(t.m_state) && t.m_state != TcpState::kTimeWait) {
        send_segment(s, wire::kTcpRst | wire::kTcpAck, t.m_snd_nxt, 0, 0, false);
        ++counters.m_tcp_resets_sent;
    }
    enter_closed(s, reason);
}

void tcp_input(Interface& iface, const wire::Ipv4Header& ip, Packet* p) {
    static_cast<void>(iface);
    ++counters.m_tcp_in;
    const size_t size = p->m_size;
    wire::TcpHeader h;
    const uint32_t pseudo = wire::pseudo_sum(ip.m_source, ip.m_destination, wire::kProtocolTcp,
                                             static_cast<uint16_t>(size));
    if (size < wire::kTcpHeader || wire::finish(wire::sum(p->bytes(), size, pseudo)) != 0 ||
        !wire::parse_tcp(p->bytes(), size, h)) {
        ++counters.m_tcp_bad;
        packet_free(p);
        return;
    }
    const uint8_t* payload = p->bytes() + h.m_header_bytes;
    const auto length = static_cast<uint32_t>(size - h.m_header_bytes);
    const uint32_t segment_length = length + ((h.m_flags & wire::kTcpSyn) != 0 ? 1 : 0) +
                                    ((h.m_flags & wire::kTcpFin) != 0 ? 1 : 0);
    Socket* match = nullptr;
    Socket* listener = nullptr;
    for (Socket& s : sockets) {
        if (!s.m_used || s.m_type != SocketType::kTcp || s.m_local_port != h.m_destination_port) {
            continue;
        }
        if (s.m_listening) {
            listener = &s;
        } else if (s.m_tcb.m_state != TcpState::kClosed &&
                   s.m_remote.m_address == ip.m_source &&
                   s.m_remote.m_port == h.m_source_port) {
            match = &s;
            break;
        }
    }
    if (match != nullptr) {
        if (match->m_tcb.m_state == TcpState::kSynSent) {
            syn_sent(*match, ip, h, segment_length);
        } else {
            segment_arrives(*match, ip, h, payload, length);
        }
    } else if (listener != nullptr) {
        if ((h.m_flags & wire::kTcpRst) != 0) {
            // nothing to reset
        } else if ((h.m_flags & wire::kTcpAck) != 0) {
            send_reset(ip, h, segment_length);
        } else if ((h.m_flags & wire::kTcpSyn) != 0) {
            passive_open(*listener, ip, h);
        }
    } else {
        send_reset(ip, h, segment_length);
    }
    packet_free(p);
}

void tcp_tick(uint64_t now) {
    for (Socket& s : sockets) {
        if (!s.m_used || s.m_type != SocketType::kTcp) {
            continue;
        }
        Tcb& t = s.m_tcb;
        if (t.m_state == TcpState::kTimeWait && now >= t.m_deadline) {
            enter_closed(s, Status::kOk);
            continue;
        }
        if (t.m_state == TcpState::kFinWait2 && s.m_orphan && now >= t.m_deadline) {
            enter_closed(s, Status::kOk);
            continue;
        }
        if (t.m_retransmit_at == 0 || now < t.m_retransmit_at) {
            continue;
        }
        const bool opening = t.m_state == TcpState::kSynSent || t.m_state == TcpState::kSynReceived;
        if (++t.m_retries > (opening ? kMaxSynRetries : kMaxRetries)) {
            if (s.m_listener != kNoSocket) {
                s.m_orphan = true;  // a passive open that never completed
            }
            tcp_abort(s, Status::kTimedOut);
            continue;
        }
        t.m_rto_ms = t.m_rto_ms * 2 < kMaxRtoMs ? t.m_rto_ms * 2 : kMaxRtoMs;
        t.m_timing = false;  // Karn: no sample across a retransmission
        t.m_cwnd = t.m_mss;
        ++t.m_retransmits;
        ++counters.m_tcp_retransmits;
        t.m_retransmit_at = now + t.m_rto_ms;
        if (t.m_state == TcpState::kSynSent) {
            send_segment(s, wire::kTcpSyn, t.m_iss, 0, 0, true);
            continue;
        }
        if (t.m_state == TcpState::kSynReceived) {
            send_segment(s, wire::kTcpSyn | wire::kTcpAck, t.m_iss, 0, 0, true);
            continue;
        }
        // Everything from the first unacknowledged byte again; the FIN too.
        if (t.m_fin_sent && !wire::seq_lt(t.m_fin_seq, t.m_snd_una)) {
            t.m_fin_sent = false;
        }
        t.m_snd_nxt = t.m_snd_una;
        const uint32_t unsent = t.m_send.m_size;
        if (t.m_snd_wnd == 0 && unsent > 0) {
            // A closed window: one byte as a probe (RFC 9293 3.8.6.1).
            // SND.NXT stays: the byte goes again with the rest unless it is taken.
            send_segment(s, wire::kTcpAck, t.m_snd_nxt, 0, 1, false);
            if (wire::seq_lt(t.m_snd_max, t.m_snd_nxt + 1)) {
                t.m_snd_max = t.m_snd_nxt + 1;
            }
            continue;
        }
        tcp_output(s);
        if (t.m_snd_nxt == t.m_snd_una && !t.m_fin_sent) {
            t.m_retransmit_at = 0;  // nothing was outstanding after all
        }
    }
}

}  // namespace internal

}  // namespace valk::net
