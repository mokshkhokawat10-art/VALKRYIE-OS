#pragma once

// The system-call ABI (ROADMAP 8.5A, ARCHITECTURE.md §9): what a ring-3
// program and the kernel agree on. Self-contained, with no kernel types, so
// that user programs can share it later (ROADMAP 8.5B).
//
// Two entries reach the same dispatcher with the same registers:
//
//   SYSCALL        the fast entry, where the CPU supports it (CPUID
//                  0x80000001 EDX bit 11); clobbers RCX (return RIP) and R11
//                  (RFLAGS), as the instruction does.
//   INT 0x80       the gate from ROADMAP 8.4; always there; clobbers nothing.
//
//   RAX            the call number (Number) in; the result out
//   RDI RSI RDX    arguments 1-3
//   R10 R8 R9      arguments 4-6 (R10, not RCX: SYSCALL overwrites RCX)
//
// Every other register comes back as it was, RCX and R11 aside after SYSCALL.
// A result of 0 or more is the call's value; a negative one is an Error. An
// argument a call does not use is ignored. 32-bit values are taken from an
// argument's low 32 bits.

#include <stddef.h>
#include <stdint.h>

namespace valk::syscall {

enum class Number : uint64_t {
    // exit(code): ends the calling process with exit code `code` (low 32 bits,
    // signed). Its other threads end too. Does not return.
    kExit = 0,
    // write(descriptor, buffer, length): writes up to kMaxWriteLength bytes
    // from the caller's memory at `buffer`. Returns the number of bytes
    // written, which is less than `length` only above kMaxWriteLength.
    // To kChannelConsole: bytes other than printable ASCII, '\n' and '\t' are
    // shown as '?'. To a descriptor from open() with kOpenWrite (ROADMAP 9.6):
    // the bytes as they are, at the descriptor's position, or at the file's
    // end with kOpenAppend; the position then follows them. Nothing is written
    // if the whole buffer cannot be read or the file cannot take all of it.
    kWrite = 1,
    // getpid(): the calling process's PID.
    kGetPid = 2,
    // yield(): lets the other ready threads run first. Returns 0.
    kYield = 3,
    // uptime(): milliseconds since the timer started.
    kUptime = 4,
    // get_process_info(pid, buffer, size): fills the ProcessRecord at `buffer`,
    // `size` bytes at least sizeof(ProcessRecord), for the calling process
    // (`pid` 0 or its own PID) or one of its children. Returns
    // sizeof(ProcessRecord).
    kGetProcessInfo = 5,
    // Files (ROADMAP 9.6). A path is NUL-terminated, at most kMaxPathLength
    // characters, and absolute: a program has no current directory.
    //
    // open(path, flags): opens the file at `path` (kOpen... below). Returns a
    // descriptor, kFirstDescriptor or more, the lowest one free in the calling
    // process. A directory opens for reading, but read() refuses it.
    kOpen = 6,
    // read(descriptor, buffer, length): reads up to kMaxReadLength bytes at the
    // descriptor's position into the caller's memory and advances it. Returns
    // the number of bytes read, 0 at the end of the file. Nothing is read, and
    // the position stays, if the whole buffer cannot be written.
    kRead = 7,
    // close(descriptor). Returns 0. A process's end closes what it left open.
    kClose = 8,
    // stat(path, buffer, size): fills the FileRecord at `buffer`, `size` bytes
    // at least sizeof(FileRecord), for the file or directory at `path`. Returns
    // sizeof(FileRecord).
    kStat = 9,
};

// The number of calls: Number values are 0 to kCallCount - 1.
inline constexpr uint64_t kCallCount = 10;

[[nodiscard]] constexpr bool is_call(uint64_t number) {
    return number < kCallCount;
}

// Arguments per call, at most.
inline constexpr size_t kMaxArguments = 6;

// Negative results. kErrorNoSuchCall is ROADMAP 8.4's value, kept.
inline constexpr int64_t kErrorNoSuchCall = -1;        // RAX is not a Number
inline constexpr int64_t kErrorInvalidArgument = -2;   // an argument out of range
inline constexpr int64_t kErrorBadAddress = -3;        // a buffer not mapped for this access
inline constexpr int64_t kErrorNotPermitted = -4;      // not the caller's to ask for; read-only file
inline constexpr int64_t kErrorNotFound = -5;          // no such process, file or directory
// ROADMAP 9.6: files.
inline constexpr int64_t kErrorBadDescriptor = -6;     // not open, or not open for this
inline constexpr int64_t kErrorTooManyFiles = -7;      // kMaxOpenFiles descriptors are open
inline constexpr int64_t kErrorNotDirectory = -8;      // a path goes through a file
inline constexpr int64_t kErrorIsDirectory = -9;       // a file operation on a directory
inline constexpr int64_t kErrorNameTooLong = -10;      // a path or a name in it
inline constexpr int64_t kErrorReadOnly = -11;         // a change on a read-only mount
inline constexpr int64_t kErrorNoSpace = -12;          // the volume is full
inline constexpr int64_t kErrorFileTooLarge = -13;     // beyond the file system's largest file
inline constexpr int64_t kErrorBusy = -14;             // the disk stayed busy: try again
inline constexpr int64_t kErrorIo = -15;               // the device failed
inline constexpr int64_t kErrorCorrupt = -16;          // the file system is damaged there
inline constexpr int64_t kErrorNoMemory = -17;         // the kernel is out of memory
inline constexpr int64_t kErrorNotSupported = -18;     // no file system can do it

// Descriptors 0-2 are the standard channels, the same in every process. Only
// the console exists so far, and only for write() (the kernel log's sinks:
// serial port and screen); any other use of 0-2 is kErrorInvalidArgument.
inline constexpr uint64_t kChannelConsole = 1;

// Descriptors from open(): each process has its own (ROADMAP 9.6).
inline constexpr uint64_t kFirstDescriptor = 3;
inline constexpr uint64_t kMaxOpenFiles = 16;

// write(), read(): the most bytes one call moves.
inline constexpr uint64_t kMaxWriteLength = 4096;
inline constexpr uint64_t kMaxReadLength = 4096;

// open(), stat(): the longest path, without its NUL.
inline constexpr uint64_t kMaxPathLength = 255;

// open() flags, combined with |: at least one of kOpenRead and kOpenWrite; the
// others need kOpenWrite. Any other bit is kErrorInvalidArgument.
inline constexpr uint64_t kOpenRead = 1u << 0;
inline constexpr uint64_t kOpenWrite = 1u << 1;
inline constexpr uint64_t kOpenCreate = 1u << 2;    // create the file if it is missing
inline constexpr uint64_t kOpenTruncate = 1u << 3;  // empty the file first
inline constexpr uint64_t kOpenAppend = 1u << 4;    // every write goes to the file's end

// get_process_info(): a process's state.
enum class ProcessState : uint8_t {
    kCreated = 0,     // no thread has run yet
    kReady = 1,       // a thread could run, none does
    kRunning = 2,     // one of its threads is on the CPU
    kBlocked = 3,     // every thread waits
    kTerminated = 4,  // its last thread has ended
    kZombie = 5,      // only its exit status is left
};

// get_process_info(): what a program may learn about a process. Fixed layout,
// little-endian, no padding the kernel leaves undefined: the kernel zeroes the
// record before filling it. No kernel or physical address is in it.
struct ProcessRecord {
    uint32_t m_pid;
    uint32_t m_parent;       // the parent's PID; 0 for the kernel
    uint8_t m_state;         // ProcessState
    uint8_t m_reserved[3];   // 0
    uint32_t m_threads;      // threads not yet freed
    uint32_t m_user_threads; // of those, threads that run in ring 3
    uint32_t m_children;     // processes whose parent it is
    uint64_t m_cpu_time_ms;  // CPU time, at the timer's resolution
    uint64_t m_start_time_ms; // uptime() when it was created
    char m_name[24];         // NUL-terminated
};

static_assert(sizeof(ProcessRecord) == 64, "ProcessRecord is ABI: its size is fixed");
static_assert(offsetof(ProcessRecord, m_state) == 8 && offsetof(ProcessRecord, m_threads) == 12 &&
                  offsetof(ProcessRecord, m_cpu_time_ms) == 24 &&
                  offsetof(ProcessRecord, m_start_time_ms) == 32 &&
                  offsetof(ProcessRecord, m_name) == 40,
              "ProcessRecord is ABI: its layout is fixed");

// stat(): what an entry is.
enum class FileType : uint8_t {
    kFile = 1,
    kDirectory = 2,
};

// stat(): attributes, FAT's. Not permissions of a user: only kAttributeReadOnly
// restricts anything (writing: kErrorNotPermitted).
inline constexpr uint32_t kAttributeReadOnly = 1u << 0;
inline constexpr uint32_t kAttributeHidden = 1u << 1;
inline constexpr uint32_t kAttributeSystem = 1u << 2;
inline constexpr uint32_t kAttributeArchive = 1u << 3;

// stat(): a date and time as the file system keeps them. m_year 0: it keeps none.
struct FileTime {
    uint16_t m_year;
    uint8_t m_month;  // 1-12
    uint8_t m_day;
    uint8_t m_hour;
    uint8_t m_minute;
    uint8_t m_second;
    uint8_t m_reserved;  // 0
};

// stat(): what a program learns about a file or directory. Fixed layout, as
// ProcessRecord.
struct FileRecord {
    uint64_t m_size;         // bytes of a file, entries of a directory
    uint64_t m_id;           // unique in its file system while it is mounted
    uint8_t m_type;          // FileType
    uint8_t m_read_only;     // 1: on a read-only mount
    uint8_t m_reserved[2];   // 0
    uint32_t m_attributes;   // kAttribute...
    FileTime m_created;
    FileTime m_modified;
    FileTime m_accessed;     // FAT: the date only
    char m_file_system[8];   // "fat32", "ramfs"; NUL-terminated
};

static_assert(sizeof(FileTime) == 8 && sizeof(FileRecord) == 56,
              "FileRecord is ABI: its size is fixed");
static_assert(offsetof(FileRecord, m_type) == 16 && offsetof(FileRecord, m_attributes) == 20 &&
                  offsetof(FileRecord, m_created) == 24 &&
                  offsetof(FileRecord, m_accessed) == 40 &&
                  offsetof(FileRecord, m_file_system) == 48,
              "FileRecord is ABI: its layout is fixed");

}  // namespace valk::syscall
