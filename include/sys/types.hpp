#pragma once

// The system service API (ROADMAP 5.1, ARCHITECTURE.md §9): what system
// services such as the shell (userspace/) may call. They include include/sys/
// and the header-only utilities of include/lib/, nothing else.
//
// The functions have the shape of the future system calls (int 0x80, P2):
// plain data in and out, copied, never a pointer into the kernel; a Status
// whose error values are negative, as the syscall ABI returns them in rax.
// Moving a service to ring 3 then means replacing the implementation
// (kernel/services/) with syscall stubs, not rewriting its callers.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"

namespace valk::sys {

enum class Status : int32_t {
    kOk = 0,
    kNotFound = -1,         // no such file, directory or entry
    kNotDirectory = -2,     // a path component, or the target, is not a directory
    kIsDirectory = -3,      // a file operation on a directory
    kExists = -4,           // the name is taken
    kInvalidArgument = -5,  // a malformed path, flag or value
    kNameTooLong = -6,      // a name or path beyond kMaxName or kMaxPath
    kNoMemory = -7,         // the kernel heap or physical memory ran out
    kBadHandle = -8,        // a handle that is not open, or open for something else
    kTooManyHandles = -9,   // every handle is in use
    kUnsupported = -10,     // the hardware or the service is not there
    kNotReady = -11,        // the service has not been started
    kIoError = -12,         // a device failed the operation (ROADMAP 9.2)
    // ROADMAP 9.4: disk file systems.
    kNoSpace = -13,         // the volume is full
    kNotEmpty = -14,        // removing a directory that has entries
    kReadOnly = -15,        // a change on a read-only file system or device
    kBusy = -16,            // a mount point, an open file, a mounted device
    kCorrupt = -17,         // the file system's structures are damaged
    kTooLarge = -18,        // beyond the file system's largest file
    // ROADMAP 9.5: rename, move and access control.
    kCrossDevice = -19,     // a move between two file systems
    kPermissionDenied = -20,  // the entry's own attributes forbid it
    // ROADMAP 9.7: programs.
    kNotExecutable = -21,     // not an ELF executable this kernel can run
    kTooManyProcesses = -22,  // no process slot left for a program
    kNotForeground = -23,     // the keyboard is another program's, or the shell's
    // ROADMAP 9.8: pipes.
    kBrokenPipe = -24,        // writing to a pipe that no process reads any more
    // ROADMAP 12: networking.
    kTimedOut = -25,          // no answer in time
    kUnreachable = -26,       // no route, no address or no DNS server
    kRefused = -27,           // nothing listens there
    kConnectionReset = -28,
    kNotConnected = -29,
    kAddressInUse = -30,      // the port is taken
    kHostNotFound = -31,      // DNS: no such name, or no address for it
};

[[nodiscard]] constexpr lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kNotFound:
        return "no such file or directory";
    case Status::kNotDirectory:
        return "not a directory";
    case Status::kIsDirectory:
        return "is a directory";
    case Status::kExists:
        return "already exists";
    case Status::kInvalidArgument:
        return "invalid argument";
    case Status::kNameTooLong:
        return "name too long";
    case Status::kNoMemory:
        return "out of memory";
    case Status::kBadHandle:
        return "bad handle";
    case Status::kTooManyHandles:
        return "too many open handles";
    case Status::kUnsupported:
        return "not supported";
    case Status::kNotReady:
        return "service not ready";
    case Status::kIoError:
        return "I/O error";
    case Status::kNoSpace:
        return "no space left on the volume";
    case Status::kNotEmpty:
        return "directory not empty";
    case Status::kReadOnly:
        return "read-only file system";
    case Status::kBusy:
        return "in use";
    case Status::kCorrupt:
        return "file system corrupted";
    case Status::kTooLarge:
        return "file too large";
    case Status::kCrossDevice:
        return "cannot move between file systems";
    case Status::kPermissionDenied:
        return "permission denied";
    case Status::kNotExecutable:
        return "not an executable program";
    case Status::kTooManyProcesses:
        return "too many processes";
    case Status::kNotForeground:
        return "not in the foreground";
    case Status::kBrokenPipe:
        return "broken pipe (no reader)";
    case Status::kTimedOut:
        return "timed out";
    case Status::kUnreachable:
        return "network unreachable";
    case Status::kRefused:
        return "connection refused";
    case Status::kConnectionReset:
        return "connection reset";
    case Status::kNotConnected:
        return "not connected";
    case Status::kAddressInUse:
        return "address in use";
    case Status::kHostNotFound:
        return "host not found";
    }
    return "unknown error";
}

// Longest file or directory name, and longest path, in characters.
inline constexpr size_t kMaxName = 63;
inline constexpr size_t kMaxPath = 255;

// Copies `text` into `out` with a terminating NUL, cut at N - 1 characters.
template <size_t N>
constexpr void copy_string(lib::StringView text, char (&out)[N]) {
    static_assert(N > 0);
    const size_t count = text.size() < N - 1 ? text.size() : N - 1;
    for (size_t i = 0; i < count; ++i) {
        out[i] = text[i];
    }
    out[count] = '\0';
}

}  // namespace valk::sys
