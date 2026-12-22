// The networking system calls (ROADMAP 12.10, syscall/abi.hpp, calls 24-33):
// sockets, name resolution and the fine clock. A handle is the stack's socket id
// (net/net.hpp), which names the socket's owner: another process's handle, a
// closed one and a made-up one are all kErrorBadDescriptor. Every buffer is
// checked before anything is sent or taken from a queue, and data moves between
// the caller's pages and the stack's packets with vmm's checked copies alone.

#include <stddef.h>
#include <stdint.h>

#include "calls.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "memory/address.hpp"
#include "memory/address_space.hpp"
#include "memory/user_access.hpp"
#include "memory/vmm.hpp"
#include "net/net.hpp"
#include "process/process_manager.hpp"
#include "syscall/abi.hpp"

namespace valk::syscall::calls {

namespace {

static_assert(kSocketUdp == static_cast<uint64_t>(net::SocketType::kUdp) &&
                  kSocketTcp == static_cast<uint64_t>(net::SocketType::kTcp) &&
                  kSocketIcmp == static_cast<uint64_t>(net::SocketType::kIcmp),
              "the ABI's socket types are the stack's");
static_assert(kMaxDatagram == net::kMaxDatagram && kMaxResolved == net::kMaxResolved &&
                  kMaxSockets == net::kMaxSocketsPerOwner,
              "the ABI's socket limits are the stack's");

// How long send() waits for room in a full TCP send buffer.
constexpr uint32_t kSendWaitMs = 1000;

[[nodiscard]] int64_t error_from(net::Status status) {
    switch (status) {
    case net::Status::kOk:
        return 0;
    case net::Status::kInvalid:
        return kErrorInvalidArgument;
    case net::Status::kNotReady:
        return kErrorNotSupported;
    case net::Status::kNoBuffers:
        return kErrorNoMemory;
    case net::Status::kTooMany:
        return kErrorTooManyFiles;
    case net::Status::kNotFound:
    case net::Status::kNotPermitted:
        return kErrorBadDescriptor;
    case net::Status::kTimedOut:
        return kErrorTimedOut;
    case net::Status::kUnreachable:
    case net::Status::kNoServer:
        return kErrorUnreachable;
    case net::Status::kRefused:
        return kErrorRefused;
    case net::Status::kReset:
        return kErrorReset;
    case net::Status::kNotConnected:
        return kErrorNotConnected;
    case net::Status::kAddressInUse:
        return kErrorAddressInUse;
    case net::Status::kHostNotFound:
        return kErrorHostNotFound;
    case net::Status::kTooLarge:
        return kErrorMessageTooLong;
    }
    return kErrorInvalidArgument;
}

// A handle as a socket id. One too large for an id becomes no socket's.
[[nodiscard]] net::SocketId socket_of(uint64_t handle) {
    return handle <= UINT32_MAX ? static_cast<net::SocketId>(handle) : net::kNoSocket;
}

// The ABI's timeout as the stack's: false beyond a day, unless it is forever.
[[nodiscard]] bool timeout_of(uint64_t value, uint32_t& out) {
    if (value == kWaitForever) {
        out = net::kForever;
        return true;
    }
    static_assert(kMaxKeyTimeout < net::kForever);
    if (value > kMaxKeyTimeout) {
        return false;
    }
    out = static_cast<uint32_t>(value);
    return true;
}

[[nodiscard]] mm::VirtAddr user_address(uint64_t value) {
    return mm::VirtAddr{static_cast<uintptr_t>(value)};
}

[[nodiscard]] bool writable(uint64_t address, uint64_t size) {
    return vmm::check_user_range(proc::current_address_space(), user_address(address), size,
                                 vmm::kUserAccessWrite) == vmm::Status::kOk;
}

template <typename Record>
[[nodiscard]] bool put_record(uint64_t address, const Record& record) {
    return vmm::copy_to_user(proc::current_address_space(), user_address(address),
                             {reinterpret_cast<const uint8_t*>(&record), sizeof(record)}) ==
           vmm::Status::kOk;
}

// The caller's memory as the stack's source and sink.
class UserSource final : public net::Source {
public:
    UserSource(uint64_t address, size_t size) : m_address(address), m_size(size) {}
    [[nodiscard]] size_t size() const override { return m_size; }
    [[nodiscard]] bool read(size_t offset, uint8_t* out, size_t count) override {
        return offset <= m_size && count <= m_size - offset &&
               vmm::copy_from_user(proc::current_address_space(),
                                   user_address(m_address + offset),
                                   {out, count}) == vmm::Status::kOk;
    }

private:
    uint64_t m_address;
    size_t m_size;
};

class UserSink final : public net::Sink {
public:
    UserSink(uint64_t address, size_t size) : m_address(address), m_size(size) {}
    [[nodiscard]] size_t capacity() const override { return m_size; }
    [[nodiscard]] bool write(size_t offset, const uint8_t* data, size_t count) override {
        return offset <= m_size && count <= m_size - offset &&
               vmm::copy_to_user(proc::current_address_space(), user_address(m_address + offset),
                                 {data, count}) == vmm::Status::kOk;
    }

private:
    uint64_t m_address;
    size_t m_size;
};

}  // namespace

int64_t socket_open(const Arguments& args) {
    if (args[0] != kSocketUdp && args[0] != kSocketTcp && args[0] != kSocketIcmp) {
        return kErrorInvalidArgument;
    }
    net::SocketId id = net::kNoSocket;
    const net::Status status =
        net::socket_open(static_cast<net::SocketType>(args[0]), proc::current_pid(), id);
    return status == net::Status::kOk ? static_cast<int64_t>(id) : error_from(status);
}

int64_t socket_bind(const Arguments& args) {
    if (args[1] > UINT16_MAX) {
        return kErrorInvalidArgument;
    }
    return error_from(net::socket_bind(socket_of(args[0]), proc::current_pid(),
                                       static_cast<uint16_t>(args[1])));
}

int64_t socket_connect(const Arguments& args) {
    uint32_t timeout = 0;
    if (args[1] > UINT32_MAX || args[2] > UINT16_MAX || !timeout_of(args[3], timeout)) {
        return kErrorInvalidArgument;
    }
    const net::Endpoint to{static_cast<uint32_t>(args[1]), static_cast<uint16_t>(args[2])};
    return error_from(
        net::socket_connect(socket_of(args[0]), proc::current_pid(), to, timeout));
}

int64_t socket_listen(const Arguments& args) {
    if (args[1] == 0 || args[1] > kMaxBacklog) {
        return kErrorInvalidArgument;
    }
    return error_from(net::socket_listen(socket_of(args[0]), proc::current_pid(),
                                         static_cast<uint32_t>(args[1])));
}

int64_t socket_accept(const Arguments& args) {
    uint32_t timeout = 0;
    if (!timeout_of(args[1], timeout)) {
        return kErrorInvalidArgument;
    }
    net::SocketId id = net::kNoSocket;
    const net::Status status =
        net::socket_accept(socket_of(args[0]), proc::current_pid(), timeout, id);
    return status == net::Status::kOk ? static_cast<int64_t>(id) : error_from(status);
}

int64_t socket_send(const Arguments& args) {
    if (args[3] > UINT32_MAX || args[4] > UINT16_MAX || (args[3] == 0 && args[4] != 0)) {
        return kErrorInvalidArgument;
    }
    // A stream takes what one call may move and says how much; a datagram beyond
    // its limit is refused whole by the stack.
    const uint64_t length = args[2] < kMaxSocketTransfer ? args[2] : kMaxSocketTransfer;
    if (vmm::check_user_range(proc::current_address_space(), user_address(args[1]), length, 0) !=
        vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    UserSource source{args[1], static_cast<size_t>(length)};
    const net::Endpoint to{static_cast<uint32_t>(args[3]), static_cast<uint16_t>(args[4])};
    size_t sent = 0;
    const net::Status status =
        net::socket_send_from(socket_of(args[0]), proc::current_pid(), source,
                              to.m_address != 0 ? &to : nullptr, kSendWaitMs, sent);
    return status == net::Status::kOk ? static_cast<int64_t>(sent) : error_from(status);
}

int64_t socket_receive(const Arguments& args) {
    uint32_t timeout = 0;
    // No room would look like the end of a stream.
    if (args[2] == 0 || !timeout_of(args[4], timeout)) {
        return kErrorInvalidArgument;
    }
    const uint64_t length = args[2] < kMaxSocketTransfer ? args[2] : kMaxSocketTransfer;
    // Before anything leaves a queue: a datagram is read only once.
    if (!writable(args[1], length) ||
        (args[3] != 0 && !writable(args[3], sizeof(SocketAddressRecord)))) {
        return kErrorBadAddress;
    }
    UserSink sink{args[1], static_cast<size_t>(length)};
    size_t received = 0;
    net::Received info;
    const net::Status status = net::socket_receive_into(socket_of(args[0]), proc::current_pid(),
                                                        sink, timeout, received, &info);
    if (status != net::Status::kOk) {
        return error_from(status);
    }
    if (args[3] != 0) {
        SocketAddressRecord record{};
        record.m_address = info.m_from.m_address;
        record.m_port = info.m_from.m_port;
        record.m_ttl = info.m_ttl;
        record.m_time_us = info.m_time_us;
        if (!put_record(args[3], record)) {
            return kErrorBadAddress;
        }
    }
    return static_cast<int64_t>(received);
}

int64_t socket_close(const Arguments& args) {
    return error_from(net::socket_close(socket_of(args[0]), proc::current_pid()));
}

int64_t resolve(const Arguments& args) {
    uint32_t timeout = 0;
    if (args[2] < sizeof(ResolveRecord) || !timeout_of(args[3], timeout)) {
        return kErrorInvalidArgument;
    }
    if (!writable(args[1], sizeof(ResolveRecord))) {
        return kErrorBadAddress;
    }
    char name[kMaxHostName + 1];
    size_t length = 0;
    if (vmm::copy_string_from_user(proc::current_address_space(), user_address(args[0]), name,
                                   length) != vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    if (length > kMaxHostName) {
        return kErrorNameTooLong;
    }
    uint32_t addresses[net::kMaxResolved] = {};
    size_t count = 0;
    if (const net::Status status = net::resolve(lib::StringView{name, length},
                                                proc::current_pid(), timeout, addresses, count);
        status != net::Status::kOk) {
        return error_from(status);
    }
    ResolveRecord record{};
    record.m_count = static_cast<uint32_t>(count);
    for (size_t i = 0; i < count && i < kMaxResolved; ++i) {
        record.m_addresses[i] = addresses[i];
    }
    if (!put_record(args[1], record)) {
        return kErrorBadAddress;
    }
    return static_cast<int64_t>(count);
}

int64_t time_us(const Arguments& /*args*/) {
    return static_cast<int64_t>(net::time_us());
}

}  // namespace valk::syscall::calls
