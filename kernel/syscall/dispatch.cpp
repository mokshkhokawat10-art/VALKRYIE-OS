// The system-call dispatcher (ROADMAP 8.5A): a table from call number to
// implementation. It knows no registers or entry instruction (syscall.hpp).

#include <stdint.h>

#include "calls.hpp"
#include "syscall/abi.hpp"
#include "syscall/syscall.hpp"

namespace valk::syscall {

namespace {

using Handler = int64_t (*)(const calls::Arguments& args);

// Indexed by Number. A number past the table is refused before the lookup, so
// ring 3 can reach these functions and nothing else.
constexpr Handler kHandlers[] = {
    &calls::exit,              // Number::kExit
    &calls::write,             // Number::kWrite
    &calls::get_pid,           // Number::kGetPid
    &calls::yield,             // Number::kYield
    &calls::uptime,            // Number::kUptime
    &calls::get_process_info,  // Number::kGetProcessInfo
    &calls::open,              // Number::kOpen
    &calls::read,              // Number::kRead
    &calls::close,             // Number::kClose
    &calls::stat,              // Number::kStat
    &calls::spawn,             // Number::kSpawn
    &calls::wait,              // Number::kWait
    &calls::terminate,         // Number::kTerminate
    &calls::read_key,          // Number::kReadKey
    &calls::change_directory,  // Number::kChangeDirectory
    &calls::current_directory, // Number::kCurrentDirectory
    &calls::read_directory,    // Number::kReadDirectory
    &calls::make_directory,    // Number::kMakeDirectory
    &calls::remove,            // Number::kRemove
    &calls::rename,            // Number::kRename
    &calls::pipe,              // Number::kPipe
    &calls::set_stream,        // Number::kSetStream
    &calls::device_info,       // Number::kDeviceInfo (ROADMAP 10.9)
    &calls::hardware_info,     // Number::kHardwareInfo
    &calls::socket_open,       // Number::kSocketOpen (ROADMAP 12.10)
    &calls::socket_bind,       // Number::kSocketBind
    &calls::socket_connect,    // Number::kSocketConnect
    &calls::socket_listen,     // Number::kSocketListen
    &calls::socket_accept,     // Number::kSocketAccept
    &calls::socket_send,       // Number::kSocketSend
    &calls::socket_receive,    // Number::kSocketReceive
    &calls::socket_close,      // Number::kSocketClose
    &calls::resolve,           // Number::kResolve
    &calls::time_us,           // Number::kTimeMicros
};

static_assert(sizeof(kHandlers) / sizeof(kHandlers[0]) == kCallCount,
              "one handler per Number, in Number order");
static_assert(static_cast<uint64_t>(Number::kExit) == 0 &&
                  static_cast<uint64_t>(Number::kWrite) == 1 &&
                  static_cast<uint64_t>(Number::kGetPid) == 2 &&
                  static_cast<uint64_t>(Number::kYield) == 3 &&
                  static_cast<uint64_t>(Number::kUptime) == 4 &&
                  static_cast<uint64_t>(Number::kGetProcessInfo) == 5 &&
                  static_cast<uint64_t>(Number::kOpen) == 6 &&
                  static_cast<uint64_t>(Number::kRead) == 7 &&
                  static_cast<uint64_t>(Number::kClose) == 8 &&
                  static_cast<uint64_t>(Number::kStat) == 9 &&
                  static_cast<uint64_t>(Number::kSpawn) == 10 &&
                  static_cast<uint64_t>(Number::kWait) == 11 &&
                  static_cast<uint64_t>(Number::kTerminate) == 12 &&
                  static_cast<uint64_t>(Number::kReadKey) == 13 &&
                  static_cast<uint64_t>(Number::kChangeDirectory) == 14 &&
                  static_cast<uint64_t>(Number::kCurrentDirectory) == 15 &&
                  static_cast<uint64_t>(Number::kReadDirectory) == 16 &&
                  static_cast<uint64_t>(Number::kMakeDirectory) == 17 &&
                  static_cast<uint64_t>(Number::kRemove) == 18 &&
                  static_cast<uint64_t>(Number::kRename) == 19 &&
                  static_cast<uint64_t>(Number::kPipe) == 20 &&
                  static_cast<uint64_t>(Number::kSetStream) == 21 &&
                  static_cast<uint64_t>(Number::kDeviceInfo) == 22 &&
                  static_cast<uint64_t>(Number::kHardwareInfo) == 23 &&
                  static_cast<uint64_t>(Number::kSocketOpen) == 24 &&
                  static_cast<uint64_t>(Number::kSocketBind) == 25 &&
                  static_cast<uint64_t>(Number::kSocketConnect) == 26 &&
                  static_cast<uint64_t>(Number::kSocketListen) == 27 &&
                  static_cast<uint64_t>(Number::kSocketAccept) == 28 &&
                  static_cast<uint64_t>(Number::kSocketSend) == 29 &&
                  static_cast<uint64_t>(Number::kSocketReceive) == 30 &&
                  static_cast<uint64_t>(Number::kSocketClose) == 31 &&
                  static_cast<uint64_t>(Number::kResolve) == 32 &&
                  static_cast<uint64_t>(Number::kTimeMicros) == 33,
              "kHandlers is in Number order");

}  // namespace

int64_t dispatch(const Request& request) {
    if (!is_call(request.m_number)) {
        return kErrorNoSuchCall;
    }
    return kHandlers[request.m_number](request.m_args);
}

}  // namespace valk::syscall
