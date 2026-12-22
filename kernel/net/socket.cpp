// Sockets (ROADMAP 12.10, include/net/net.hpp): the table, UDP and ICMP echo
// datagram sockets, the TCP sockets' calls (the protocol is tcp.cpp), the
// kernel's own ping, and the byte ring of the TCP buffers.
//
// - A socket id carries a generation: an id of a closed socket never finds the
//   socket that took its slot later.
// - A call that waits sleeps on the socket's wait queue for at most a second at
//   a time, then looks the socket up again by id: if it was closed meanwhile
//   (its process ended, or the stack released it) the call returns kNotFound.
// - Datagram queues hold at most kMaxDatagramQueue packets; more are dropped.

#include <stddef.h>
#include <stdint.h>

#include "lib/bytes.hpp"
#include "memory/heap.hpp"
#include "net/net.hpp"
#include "net/wire.hpp"
#include "net_internal.hpp"
#include "process/scheduler.hpp"

namespace valk::net {

namespace internal {

constinit Socket sockets[kMaxSockets] = {};

}  // namespace internal

namespace {

using namespace internal;

constexpr uint16_t kFirstEphemeral = 49152;
constexpr uint64_t kWaitSliceMs = 1000;
constexpr uint32_t kMaxGeneration = 30'000;
constinit uint16_t next_ephemeral = kFirstEphemeral;

class SpanSource final : public Source {
public:
    explicit SpanSource(lib::Span<const uint8_t> data) : m_data(data) {}
    [[nodiscard]] size_t size() const override { return m_data.size(); }
    [[nodiscard]] bool read(size_t offset, uint8_t* out, size_t count) override {
        if (offset > m_data.size() || count > m_data.size() - offset) {
            return false;
        }
        memcpy(out, m_data.data() + offset, count);
        return true;
    }

private:
    lib::Span<const uint8_t> m_data;
};

class SpanSink final : public Sink {
public:
    explicit SpanSink(lib::Span<uint8_t> room) : m_room(room) {}
    [[nodiscard]] size_t capacity() const override { return m_room.size(); }
    [[nodiscard]] bool write(size_t offset, const uint8_t* data, size_t count) override {
        if (offset > m_room.size() || count > m_room.size() - offset) {
            return false;
        }
        memcpy(m_room.data() + offset, data, count);
        return true;
    }

private:
    lib::Span<uint8_t> m_room;
};

[[nodiscard]] Socket* lookup(SocketId id, uint32_t owner, Status& status) {
    Socket* s = find_socket(id);
    if (s == nullptr || s->m_orphan) {
        status = Status::kNotFound;
        return nullptr;
    }
    if (s->m_owner != owner || s->m_listener != kNoSocket) {
        status = Status::kNotPermitted;
        return nullptr;
    }
    return s;
}

[[nodiscard]] uint64_t deadline_of(uint32_t timeout_ms) {
    return timeout_ms == kForever ? ~uint64_t{0} : now_ms() + timeout_ms;
}

// Sleeps until woken or a slice has passed; false once the deadline is past.
// Interrupts off on entry and on return.
[[nodiscard]] bool wait(Socket& s, uint64_t deadline) {
    const uint64_t now = now_ms();
    if (now >= deadline) {
        return false;
    }
    const uint64_t left = deadline - now;
    static_cast<void>(sched::wait_for(s.m_waiters, left < kWaitSliceMs ? left : kWaitSliceMs));
    return true;
}

[[nodiscard]] bool port_taken(SocketType type, uint16_t port) {
    for (const Socket& s : sockets) {
        if (s.m_used && s.m_type == type && s.m_local_port == port) {
            return true;
        }
    }
    return false;
}

void close_socket(Socket& s) {
    switch (s.m_type) {
    case SocketType::kUdp:
    case SocketType::kIcmp:
        socket_release(s);
        return;
    case SocketType::kTcp:
        if (s.m_listening) {
            // Passive opens nobody accepted go with it.
            for (Socket& child : sockets) {
                if (child.m_used && child.m_listener == s.m_id) {
                    child.m_listener = kNoSocket;
                    child.m_orphan = true;
                    tcp_abort(child, Status::kReset);
                }
            }
            socket_release(s);
            return;
        }
        tcp_close(s);
        return;
    }
}

}  // namespace

// ---- Internal --------------------------------------------------------------------------------

namespace internal {

uint32_t ByteRing::append(const uint8_t* data, uint32_t count) {
    const uint32_t n = count < room() ? count : room();
    const uint32_t tail = (m_head + m_size) % m_capacity;
    const uint32_t first = n < m_capacity - tail ? n : m_capacity - tail;
    memcpy(m_data + tail, data, first);
    memcpy(m_data, data + first, n - first);
    m_size += n;
    return n;
}

uint32_t ByteRing::append(Source& source, size_t offset, uint32_t count) {
    const uint32_t n = count < room() ? count : room();
    const uint32_t tail = (m_head + m_size) % m_capacity;
    const uint32_t first = n < m_capacity - tail ? n : m_capacity - tail;
    if (!source.read(offset, m_data + tail, first) ||
        !source.read(offset + first, m_data, n - first)) {
        return 0;
    }
    m_size += n;
    return n;
}

void ByteRing::peek(uint32_t offset, uint8_t* out, uint32_t count) const {
    const uint32_t start = (m_head + offset) % m_capacity;
    const uint32_t first = count < m_capacity - start ? count : m_capacity - start;
    memcpy(out, m_data + start, first);
    memcpy(out + first, m_data, count - first);
}

bool ByteRing::peek_into(uint32_t offset, Sink& sink, size_t sink_offset, uint32_t count) const {
    const uint32_t start = (m_head + offset) % m_capacity;
    const uint32_t first = count < m_capacity - start ? count : m_capacity - start;
    return sink.write(sink_offset, m_data + start, first) &&
           sink.write(sink_offset + first, m_data, count - first);
}

void ByteRing::drop(uint32_t count) {
    count = count < m_size ? count : m_size;
    m_head = (m_head + count) % m_capacity;
    m_size -= count;
    if (m_size == 0) {
        m_head = 0;
    }
}

Socket* find_socket(SocketId id) {
    if (id == kNoSocket) {
        return nullptr;
    }
    Socket& s = sockets[(id - 1) % kMaxSockets];
    return s.m_used && s.m_id == id ? &s : nullptr;
}

Socket* socket_alloc(SocketType type, uint32_t owner) {
    size_t owned = 0;
    Socket* slot = nullptr;
    for (Socket& s : sockets) {
        if (!s.m_used) {
            if (slot == nullptr) {
                slot = &s;
            }
        } else if (s.m_owner == owner && !s.m_orphan) {
            ++owned;
        }
    }
    if (slot == nullptr || owned >= kMaxSocketsPerOwner) {
        return nullptr;
    }
    ByteRing send;
    ByteRing receive;
    if (type == SocketType::kTcp) {
        send.m_data = static_cast<uint8_t*>(heap::kmalloc(kTcpBufferBytes));
        receive.m_data = static_cast<uint8_t*>(heap::kmalloc(kTcpBufferBytes));
        if (send.m_data == nullptr || receive.m_data == nullptr) {
            heap::kfree(send.m_data);
            heap::kfree(receive.m_data);
            ++counters.m_no_buffers;
            return nullptr;
        }
        send.m_capacity = kTcpBufferBytes;
        receive.m_capacity = kTcpBufferBytes;
    }
    const auto index = static_cast<uint32_t>(slot - sockets);
    const uint32_t generation = slot->m_generation % kMaxGeneration + 1;
    *slot = Socket{};
    slot->m_used = true;
    slot->m_type = type;
    slot->m_owner = owner;
    slot->m_generation = generation;
    slot->m_id = generation * static_cast<uint32_t>(kMaxSockets) + index + 1;
    slot->m_tcb.m_send = send;
    slot->m_tcb.m_receive = receive;
    return slot;
}

void socket_release(Socket& s) {
    free_queue(s.m_queue);
    heap::kfree(s.m_tcb.m_send.m_data);
    heap::kfree(s.m_tcb.m_receive.m_data);
    sched::wake_all(s.m_waiters);  // a waiter looks it up again and finds it gone
    const uint32_t generation = s.m_generation;
    s = Socket{};
    s.m_generation = generation;
}

void socket_wake(Socket& s) {
    sched::wake_all(s.m_waiters);
}

uint16_t ephemeral_port(SocketType type) {
    for (uint32_t tries = 0; tries < 65536 - kFirstEphemeral; ++tries) {
        const uint16_t port = next_ephemeral;
        next_ephemeral = next_ephemeral == 65535 ? kFirstEphemeral
                                                 : static_cast<uint16_t>(next_ephemeral + 1);
        if (!port_taken(type, port)) {
            return port;
        }
    }
    return 0;
}

Socket* find_datagram_socket(SocketType type, uint16_t port, uint32_t local_address,
                             uint32_t remote_address, uint16_t remote_port) {
    for (Socket& s : sockets) {
        if (!s.m_used || s.m_orphan || s.m_type != type || s.m_local_port != port) {
            continue;
        }
        if (s.m_local_address != 0 && local_address != 0 && s.m_local_address != local_address) {
            continue;
        }
        if (s.m_connected && (s.m_remote.m_address != remote_address ||
                              (type == SocketType::kUdp && s.m_remote.m_port != remote_port))) {
            continue;
        }
        return &s;
    }
    return nullptr;
}

}  // namespace internal

// ---- Public ----------------------------------------------------------------------------------

Status socket_open(SocketType type, uint32_t owner, SocketId& out) {
    if (!ready()) {
        return Status::kNotReady;
    }
    if (type != SocketType::kUdp && type != SocketType::kTcp && type != SocketType::kIcmp) {
        return Status::kInvalid;
    }
    const Guard guard;
    Socket* s = socket_alloc(type, owner);
    if (s == nullptr) {
        return Status::kTooMany;
    }
    if (type == SocketType::kIcmp) {
        s->m_local_port = ephemeral_port(type);  // the echo identifier
    }
    out = s->m_id;
    return Status::kOk;
}

Status socket_bind(SocketId id, uint32_t owner, uint16_t port) {
    const Guard guard;
    Status status = Status::kOk;
    Socket* s = lookup(id, owner, status);
    if (s == nullptr) {
        return status;
    }
    if (s->m_type == SocketType::kIcmp || s->m_local_port != 0 ||
        (s->m_type == SocketType::kTcp && s->m_tcb.m_state != TcpState::kClosed)) {
        return Status::kInvalid;
    }
    if (port == 0) {
        port = ephemeral_port(s->m_type);
        if (port == 0) {
            return Status::kAddressInUse;
        }
    } else if (port_taken(s->m_type, port)) {
        return Status::kAddressInUse;
    }
    s->m_local_port = port;
    return Status::kOk;
}

Status socket_connect(SocketId id, uint32_t owner, Endpoint to, uint32_t timeout_ms) {
    const Guard guard;
    Status status = Status::kOk;
    Socket* s = lookup(id, owner, status);
    if (s == nullptr) {
        return status;
    }
    if (to.m_address == 0 || (s->m_type != SocketType::kIcmp && to.m_port == 0)) {
        return Status::kInvalid;
    }
    if (s->m_type != SocketType::kTcp) {
        if (s->m_type == SocketType::kUdp && s->m_local_port == 0) {
            s->m_local_port = ephemeral_port(SocketType::kUdp);
        }
        s->m_remote = to;
        s->m_connected = true;
        return Status::kOk;
    }
    if (s->m_listening || s->m_tcb.m_state != TcpState::kClosed) {
        return Status::kInvalid;
    }
    if (const Status started = tcp_connect(*s, to); started != Status::kOk) {
        return started;
    }
    const uint64_t deadline = deadline_of(timeout_ms);
    for (;;) {
        if (s->m_tcb.m_state == TcpState::kEstablished ||
            s->m_tcb.m_state == TcpState::kCloseWait) {
            return Status::kOk;
        }
        if (s->m_tcb.m_state == TcpState::kClosed) {
            return s->m_error != Status::kOk ? s->m_error : Status::kRefused;
        }
        if (!wait(*s, deadline)) {
            tcp_abort(*s, Status::kTimedOut);
            return Status::kTimedOut;
        }
        s = lookup(id, owner, status);
        if (s == nullptr) {
            return status;
        }
    }
}

Status socket_listen(SocketId id, uint32_t owner, uint32_t backlog) {
    const Guard guard;
    Status status = Status::kOk;
    Socket* s = lookup(id, owner, status);
    if (s == nullptr) {
        return status;
    }
    if (s->m_type != SocketType::kTcp || s->m_local_port == 0 ||
        s->m_tcb.m_state != TcpState::kClosed) {
        return Status::kInvalid;
    }
    for (const Socket& other : sockets) {
        if (&other != s && other.m_used && other.m_type == SocketType::kTcp &&
            other.m_listening && other.m_local_port == s->m_local_port) {
            return Status::kAddressInUse;
        }
    }
    s->m_listening = true;
    s->m_backlog = backlog == 0 ? 1 : backlog > 8 ? 8 : backlog;
    s->m_tcb.m_state = TcpState::kListen;
    return Status::kOk;
}

Status socket_accept(SocketId id, uint32_t owner, uint32_t timeout_ms, SocketId& out) {
    const Guard guard;
    Status status = Status::kOk;
    Socket* s = lookup(id, owner, status);
    if (s == nullptr) {
        return status;
    }
    if (!s->m_listening) {
        return Status::kInvalid;
    }
    const uint64_t deadline = deadline_of(timeout_ms);
    for (;;) {
        for (Socket& child : sockets) {
            if (child.m_used && child.m_listener == id && child.m_acceptable) {
                child.m_listener = kNoSocket;
                child.m_acceptable = false;
                child.m_owner = owner;
                out = child.m_id;
                return Status::kOk;
            }
        }
        if (!wait(*s, deadline)) {
            return Status::kTimedOut;
        }
        s = lookup(id, owner, status);
        if (s == nullptr) {
            return status;
        }
    }
}

Status socket_send_from(SocketId id, uint32_t owner, Source& data, const Endpoint* to,
                        uint32_t timeout_ms, size_t& sent) {
    sent = 0;
    const Guard guard;
    Status status = Status::kOk;
    Socket* s = lookup(id, owner, status);
    if (s == nullptr) {
        return status;
    }
    const size_t size = data.size();
    if (s->m_type != SocketType::kTcp) {
        Endpoint destination;
        if (to != nullptr) {
            destination = *to;
        } else if (s->m_connected) {
            destination = s->m_remote;
        } else {
            return Status::kNotConnected;
        }
        if (destination.m_address == 0 ||
            (s->m_type == SocketType::kUdp && destination.m_port == 0)) {
            return Status::kInvalid;
        }
        if (size > kMaxDatagram) {
            return Status::kTooLarge;
        }
        if (s->m_type == SocketType::kIcmp && size < wire::kIcmpHeader) {
            return Status::kInvalid;
        }
        Packet* p = packet_alloc();
        if (p == nullptr) {
            return Status::kNoBuffers;
        }
        p->prepare_output();
        if (!data.read(0, p->bytes(), size)) {
            packet_free(p);
            return Status::kInvalid;
        }
        p->m_size = size;
        Status result = Status::kOk;
        if (s->m_type == SocketType::kUdp) {
            if (s->m_local_port == 0) {
                s->m_local_port = ephemeral_port(SocketType::kUdp);
            }
            result = udp_output(p, s->m_local_address, s->m_local_port, destination.m_address,
                                destination.m_port);
        } else {
            uint8_t* m = p->bytes();
            if (m[0] != wire::kIcmpEchoRequest || m[1] != 0) {
                packet_free(p);
                return Status::kInvalid;
            }
            wire::store16(m + 4, s->m_local_port);  // the identifier
            wire::store16(m + 2, 0);
            wire::store16(m + 2, wire::finish(wire::sum(m, size)));
            ++counters.m_icmp_out;
            result = ip_output(p, 0, destination.m_address, wire::kProtocolIcmp);
        }
        if (result == Status::kOk) {
            sent = size;
        }
        return result;
    }
    // TCP: into the send buffer, as much as fits.
    const uint64_t deadline = deadline_of(timeout_ms);
    for (;;) {
        Tcb& t = s->m_tcb;
        if (t.m_state != TcpState::kEstablished && t.m_state != TcpState::kCloseWait) {
            if (t.m_state == TcpState::kSynSent || t.m_state == TcpState::kSynReceived) {
                return Status::kNotConnected;
            }
            return s->m_error != Status::kOk ? s->m_error : Status::kNotConnected;
        }
        if (t.m_close_queued) {
            return Status::kNotConnected;
        }
        if (size == 0) {
            return Status::kOk;
        }
        if (t.m_send.room() > 0) {
            const uint32_t want = size < t.m_send.room() ? static_cast<uint32_t>(size)
                                                         : t.m_send.room();
            const uint32_t taken = t.m_send.append(data, 0, want);
            if (taken == 0) {
                return Status::kInvalid;  // the source could not be read
            }
            sent = taken;
            tcp_output(*s);
            return Status::kOk;
        }
        if (!wait(*s, deadline)) {
            return Status::kTimedOut;
        }
        s = lookup(id, owner, status);
        if (s == nullptr) {
            return status;
        }
    }
}

Status socket_receive_into(SocketId id, uint32_t owner, Sink& out, uint32_t timeout_ms,
                           size_t& received, Received* info) {
    received = 0;
    const Guard guard;
    Status status = Status::kOk;
    Socket* s = lookup(id, owner, status);
    if (s == nullptr) {
        return status;
    }
    if (s->m_listening) {
        return Status::kInvalid;
    }
    const uint64_t deadline = deadline_of(timeout_ms);
    for (;;) {
        if (s->m_type != SocketType::kTcp) {
            if (Packet* p = s->m_queue.pop()) {
                const size_t n = p->m_size < out.capacity() ? p->m_size : out.capacity();
                const bool written = out.write(0, p->bytes(), n);
                if (info != nullptr) {
                    info->m_from = Endpoint{p->m_from_address, p->m_from_port};
                    info->m_ttl = p->m_ttl;
                    info->m_time_us = p->m_time_us;
                }
                packet_free(p);
                if (!written) {
                    return Status::kInvalid;
                }
                received = n;
                return Status::kOk;
            }
            if (s->m_error != Status::kOk) {
                const Status error = s->m_error;
                s->m_error = Status::kOk;
                return error;
            }
        } else {
            Tcb& t = s->m_tcb;
            if (t.m_receive.m_size > 0) {
                const uint32_t n = t.m_receive.m_size < out.capacity()
                                       ? t.m_receive.m_size
                                       : static_cast<uint32_t>(out.capacity());
                if (!t.m_receive.peek_into(0, out, 0, n)) {
                    return Status::kInvalid;
                }
                t.m_receive.drop(n);
                tcp_after_read(*s);
                if (info != nullptr) {
                    info->m_from = s->m_remote;
                }
                received = n;
                return Status::kOk;
            }
            if (t.m_peer_fin) {
                return Status::kOk;  // 0 bytes: the peer closed
            }
            if (t.m_state == TcpState::kClosed) {
                return s->m_error != Status::kOk ? s->m_error : Status::kNotConnected;
            }
        }
        if (timeout_ms == 0 || !wait(*s, deadline)) {
            return Status::kTimedOut;
        }
        s = lookup(id, owner, status);
        if (s == nullptr) {
            return status;
        }
    }
}

Status socket_send(SocketId id, uint32_t owner, lib::Span<const uint8_t> data, const Endpoint* to,
                   uint32_t timeout_ms, size_t& sent) {
    SpanSource source{data};
    return socket_send_from(id, owner, source, to, timeout_ms, sent);
}

Status socket_receive(SocketId id, uint32_t owner, lib::Span<uint8_t> buffer, uint32_t timeout_ms,
                      size_t& received, Received* info) {
    SpanSink sink{buffer};
    return socket_receive_into(id, owner, sink, timeout_ms, received, info);
}

Status socket_close(SocketId id, uint32_t owner) {
    const Guard guard;
    Status status = Status::kOk;
    Socket* s = lookup(id, owner, status);
    if (s == nullptr) {
        return status;
    }
    close_socket(*s);
    return Status::kOk;
}

void close_sockets_of(uint32_t owner) {
    const Guard guard;
    for (Socket& s : sockets) {
        if (s.m_used && !s.m_orphan && s.m_owner == owner && s.m_listener == kNoSocket) {
            close_socket(s);
        }
    }
}

lib::StringView tcp_state_name(TcpState state) {
    switch (state) {
    case TcpState::kClosed:
        return "CLOSED";
    case TcpState::kListen:
        return "LISTEN";
    case TcpState::kSynSent:
        return "SYN_SENT";
    case TcpState::kSynReceived:
        return "SYN_RECEIVED";
    case TcpState::kEstablished:
        return "ESTABLISHED";
    case TcpState::kFinWait1:
        return "FIN_WAIT_1";
    case TcpState::kFinWait2:
        return "FIN_WAIT_2";
    case TcpState::kCloseWait:
        return "CLOSE_WAIT";
    case TcpState::kClosing:
        return "CLOSING";
    case TcpState::kLastAck:
        return "LAST_ACK";
    case TcpState::kTimeWait:
        return "TIME_WAIT";
    }
    return "?";
}

bool socket_info(size_t index, SocketInfo& out) {
    const Guard guard;
    size_t seen = 0;
    for (const Socket& s : sockets) {
        if (!s.m_used || seen++ != index) {
            continue;
        }
        out = SocketInfo{};
        out.m_id = s.m_id;
        out.m_type = s.m_type;
        out.m_owner = s.m_owner;
        out.m_local = Endpoint{s.m_local_address, s.m_local_port};
        out.m_remote = s.m_remote;
        out.m_state = s.m_tcb.m_state;
        out.m_orphan = s.m_orphan;
        if (s.m_type == SocketType::kTcp) {
            out.m_received_queued = s.m_tcb.m_receive.m_size;
            out.m_send_queued = s.m_tcb.m_send.m_size;
            out.m_retransmits = s.m_tcb.m_retransmits;
        } else {
            out.m_received_queued = s.m_queue.m_count;
        }
        return true;
    }
    return false;
}

Status ping(uint32_t address, uint32_t owner, uint16_t sequence, uint16_t payload,
            uint32_t timeout_ms, PingResult& out) {
    constexpr size_t kMaxPayload = 248;
    if (payload > kMaxPayload) {
        return Status::kTooLarge;
    }
    SocketId id = kNoSocket;
    if (const Status opened = socket_open(SocketType::kIcmp, owner, id); opened != Status::kOk) {
        return opened;
    }
    uint8_t message[wire::kIcmpHeader + kMaxPayload] = {};
    message[0] = wire::kIcmpEchoRequest;
    wire::store16(message + 6, sequence);
    for (size_t i = 0; i < payload; ++i) {
        message[wire::kIcmpHeader + i] = static_cast<uint8_t>('a' + i % 26);
    }
    const Endpoint to{address, 0};
    size_t sent = 0;
    const uint64_t start = time_us();
    Status status = socket_send(id, owner, lib::Span<const uint8_t>{message, wire::kIcmpHeader + payload},
                                &to, 0, sent);
    const uint64_t deadline = now_ms() + timeout_ms;
    while (status == Status::kOk) {
        const uint64_t now = now_ms();
        if (now >= deadline) {
            status = Status::kTimedOut;
            break;
        }
        uint8_t reply[wire::kIcmpHeader + kMaxPayload];
        size_t received = 0;
        Received info;
        status = socket_receive(id, owner, lib::Span<uint8_t>{reply}, static_cast<uint32_t>(deadline - now),
                                received, &info);
        if (status == Status::kOk && received >= wire::kIcmpHeader &&
            info.m_from.m_address == address && wire::load16(reply + 6) == sequence) {
            out.m_rtt_us = static_cast<uint32_t>(info.m_time_us > start ? info.m_time_us - start : 0);
            out.m_ttl = info.m_ttl;
            out.m_bytes = static_cast<uint32_t>(received);
            break;
        }
    }
    static_cast<void>(socket_close(id, owner));
    return status;
}

}  // namespace valk::net
