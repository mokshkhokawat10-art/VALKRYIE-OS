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
    // Files (ROADMAP 9.6). A path is NUL-terminated and at most kMaxPathLength
    // characters. Since ROADMAP 9.8 it may be relative: to the calling process's
    // current directory (kChangeDirectory below), which a program inherits from
    // the process that started it.
    //
    // open(path, flags): opens the file at `path` (kOpen... below). Returns a
    // descriptor, kFirstDescriptor or more, the lowest one free in the calling
    // process. A directory opens for reading, but read() refuses it.
    kOpen = 6,
    // read(descriptor, buffer, length): reads up to kMaxReadLength bytes at the
    // descriptor's position into the caller's memory and advances it. Returns
    // the number of bytes read, 0 at the end of the file. Nothing is read, and
    // the position stays, if the whole buffer cannot be written.
    // From kChannelInput (ROADMAP 9.7), the keyboard: waits while the user edits a
    // line on the terminal and returns it with its '\n', or as much as `length`
    // allows; the rest is the next read()'s. 0 is the end of the input, Ctrl+D on
    // an empty line. kErrorNotForeground unless the caller has the keyboard.
    kRead = 7,
    // close(descriptor). Returns 0. A process's end closes what it left open.
    kClose = 8,
    // stat(path, buffer, size): fills the FileRecord at `buffer`, `size` bytes
    // at least sizeof(FileRecord), for the file or directory at `path`. Returns
    // sizeof(FileRecord).
    kStat = 9,
    // Programs (ROADMAP 9.7).
    //
    // spawn(path, arguments, count, flags): starts the ELF executable at `path`
    // in a new process, a child of the caller, and returns its PID without
    // waiting for it. The child inherits the caller's current directory and its
    // standard input and output (ROADMAP 9.8). `arguments` is the address of `count` addresses, at most
    // kMaxProgramArguments, each of a NUL-terminated string; the new program
    // finds them after its path, which is its argument 0. flags: kSpawnForeground
    // or 0. Nothing has been started if an error is returned.
    kSpawn = 10,
    // wait(pid, buffer, size, flags): waits until child `pid`, or with 0 any
    // child, has ended, and fills the ExitRecord at `buffer`, `size` bytes at
    // least sizeof(ExitRecord). Returns the child's PID. Each end is reported
    // once; until then the child keeps its place in the process table. With
    // kWaitNoHang it returns 0 if none has ended yet. kErrorNotFound for a PID
    // that does not exist, or without children; kErrorNotPermitted for a process
    // that is not the caller's child.
    kWait = 11,
    // terminate(pid, code): ends the caller's child `pid` with exit code `code`
    // (low 32 bits, signed). Returns 0, also for one that has ended already;
    // wait() then tells which. A child's own children are not the caller's:
    // kErrorNotPermitted, as for any other process.
    kTerminate = 12,
    // read_key(buffer, size, timeout): waits for a key and fills the KeyRecord at
    // `buffer`, `size` bytes at least sizeof(KeyRecord). `timeout` is in
    // milliseconds, at most kMaxKeyTimeout, or kWaitForever. Returns
    // sizeof(KeyRecord), or 0 if the time ran out. Only presses are reported,
    // repeated ones too, and not those of Shift, Ctrl and the like on their own;
    // Ctrl+C never is: it ends the program. Nothing is shown on the screen.
    // kErrorNotForeground unless the caller has the keyboard.
    kReadKey = 13,
    // Directories, pipes and standard streams (ROADMAP 9.8).
    //
    // change_directory(path): makes the directory at `path` the caller's current
    // directory. Returns 0. kErrorNotDirectory for a file. While a process is in a
    // directory, nobody can remove, move or unmount it (kErrorBusy).
    kChangeDirectory = 14,
    // current_directory(buffer, size): copies the caller's current directory,
    // absolute and normalized, with a NUL, into `buffer` of `size` bytes. Returns
    // its length without the NUL; kErrorNameTooLong if `size` is too small.
    kCurrentDirectory = 15,
    // read_directory(descriptor, index, buffer, size): fills the DirRecord at
    // `buffer`, `size` bytes at least sizeof(DirRecord), with entry `index` (0
    // first) of the directory open on `descriptor`. Returns sizeof(DirRecord), or
    // 0 past the last entry. kErrorNotDirectory for a file.
    kReadDirectory = 16,
    // make_directory(path): creates an empty directory; its parent must exist.
    // Returns 0. kErrorExists for a name that is taken.
    kMakeDirectory = 17,
    // remove(path): removes a file or an empty directory. Returns 0.
    // kErrorNotEmpty; kErrorBusy for an open file, a mount point, or a directory
    // some process is in.
    kRemove = 18,
    // rename(from, to): renames or moves a file or directory; `to` must not exist,
    // its directory must, both on one file system. Returns 0. kErrorExists,
    // kErrorCrossDevice; kErrorInvalidArgument for a directory moved into itself.
    kRename = 19,
    // pipe(buffer, size): creates a pipe and fills the PipeRecord at `buffer`,
    // `size` bytes at least sizeof(PipeRecord), with two new descriptors: one to
    // read from it, one to write to it. Returns 0. What is written waits in the
    // kernel, kPipeCapacity bytes at most: write() waits for room, read() for data.
    // read() returns 0 once no descriptor or stream for writing is left;
    // write() fails with kErrorBrokenPipe once none for reading is.
    kPipe = 20,
    // set_stream(stream, descriptor): makes the open `descriptor` the caller's
    // standard input (kStreamInput: read() of kChannelInput reads it) or standard
    // output (kStreamOutput: write() of kChannelConsole writes to it), or, with a
    // descriptor below kFirstDescriptor, the keyboard or the console again.
    // Returns 0. The stream keeps the file or pipe after the descriptor is closed.
    // A program inherits both streams from the process that starts it: how a
    // parent gives a child a file or a pipe as its input or output.
    kSetStream = 21,
    // Hardware (ROADMAP 10.9). Read-only: managing devices stays with the
    // kernel's own services (the shell, the desktop), never ring 3.
    //
    // device_info(index, buffer, size): fills the DeviceRecord at `buffer`, `size`
    // bytes at least sizeof(DeviceRecord), with device `index` (0 first) of the
    // kernel's device registry, in id order. Returns sizeof(DeviceRecord), or 0
    // past the last.
    kDeviceInfo = 22,
    // hardware_info(buffer, size): fills the HardwareRecord at `buffer`, `size`
    // bytes at least sizeof(HardwareRecord): ACPI, processors, interrupt
    // controllers, PCI, power management and the registry's counts. Returns
    // sizeof(HardwareRecord).
    kHardwareInfo = 23,
    // Networking (ROADMAP 12.10). A socket is a handle of its own, not a file
    // descriptor: read() and write() do not take it. It belongs to the process
    // that opened it (or accepted it), and the process's end closes it.
    // `timeout` is in milliseconds, or kWaitForever; 0 does not wait.
    //
    // socket_open(type): a new socket, kSocketUdp, kSocketTcp or kSocketIcmp (echo
    // requests and replies: ping). Returns its handle (1 or more).
    kSocketOpen = 24,
    // socket_bind(handle, port): UDP or TCP: the local port, 1-65535, or 0 for an
    // ephemeral one (49152-65535). Returns 0. kErrorAddressInUse.
    kSocketBind = 25,
    // socket_connect(handle, address, port, timeout): TCP: the three-way handshake
    // to address:port (address in host byte order: 10.0.2.2 is 0x0A000202).
    // kErrorRefused, kErrorTimedOut, kErrorUnreachable. UDP: the destination of a
    // send() without one, and the only source receive() then accepts. ICMP: the
    // destination. Returns 0.
    kSocketConnect = 26,
    // socket_listen(handle, backlog): TCP, bound: waits for connections, at most
    // `backlog` (1-8) of them not yet accepted. Returns 0.
    kSocketListen = 27,
    // socket_accept(handle, timeout): the next established connection of a
    // listening socket, as a new handle.
    kSocketAccept = 28,
    // socket_send(handle, buffer, length, address, port): TCP: up to `length`
    // bytes (at most kMaxSocketTransfer) into the send buffer; returns how many
    // (fewer when it is full; waits up to a second for room for at least one).
    // UDP: one datagram of at most kMaxDatagram bytes to address:port, or with
    // address 0 to the connected destination. ICMP: one echo request, the
    // message from its 8-byte header on (type 8, code 0); the kernel fills in
    // the identifier and the checksum. Returns the bytes sent.
    kSocketSend = 29,
    // socket_receive(handle, buffer, length, record, timeout): TCP: what has
    // arrived, up to `length` bytes; 0 once the peer has closed. UDP: one
    // datagram, cut to `length`. ICMP: one echo reply to this socket's requests.
    // If `record` is not 0, the SocketAddressRecord there gets the sender, the
    // TTL and the time the kernel took it in. Returns the bytes copied;
    // kErrorTimedOut when nothing came in time.
    kSocketReceive = 30,
    // socket_close(handle). Returns 0. TCP: the queued data goes out first, then
    // FIN; the connection finishes without the program.
    kSocketClose = 31,
    // resolve(name, record, size, timeout): the IPv4 addresses of a host name
    // (NUL-terminated, at most 253 characters), by DNS or the kernel's cache; a
    // dotted quad is its own answer. Fills the ResolveRecord at `record` and
    // returns the number of addresses. kErrorHostNotFound.
    kResolve = 32,
    // time_us(): microseconds since boot, finer than uptime() (the timer's
    // counter between ticks). For round-trip times.
    kTimeMicros = 33,
};

// The number of calls: Number values are 0 to kCallCount - 1.
inline constexpr uint64_t kCallCount = 34;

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
// ROADMAP 9.7: programs.
inline constexpr int64_t kErrorNotExecutable = -19;    // not an ELF executable the kernel can run
inline constexpr int64_t kErrorTooManyProcesses = -20;  // no process slot left for a program
inline constexpr int64_t kErrorNotForeground = -21;    // the keyboard is not the caller's
// ROADMAP 9.8: directories and pipes.
inline constexpr int64_t kErrorBrokenPipe = -22;       // a pipe that no process reads any more
inline constexpr int64_t kErrorExists = -23;           // the name is taken
inline constexpr int64_t kErrorNotEmpty = -24;         // removing a directory with entries
inline constexpr int64_t kErrorCrossDevice = -25;      // a move between two file systems
// ROADMAP 12: networking.
inline constexpr int64_t kErrorTimedOut = -26;         // nothing arrived, or no answer, in time
inline constexpr int64_t kErrorUnreachable = -27;      // no route, no address, no DNS server, no ARP answer
inline constexpr int64_t kErrorRefused = -28;          // TCP: the peer answered with RST
inline constexpr int64_t kErrorReset = -29;            // TCP: the connection was reset
inline constexpr int64_t kErrorNotConnected = -30;     // not (or no longer) connected
inline constexpr int64_t kErrorAddressInUse = -31;     // the port is taken
inline constexpr int64_t kErrorHostNotFound = -32;     // DNS: no such name, or no address for it
inline constexpr int64_t kErrorMessageTooLong = -33;   // beyond one datagram: no fragmentation

// Descriptors 0-2 are the standard channels: the standard input, for read() only
// (ROADMAP 9.7), and the standard output, for write() only. By default they are
// the keyboard and the console (the kernel log's sinks: serial port and screen);
// set_stream() (ROADMAP 9.8) or the parent's streams make them a file or a pipe.
// A redirected input is read one line at a time, as the keyboard is. Any other
// use of 0-2 is kErrorInvalidArgument.
inline constexpr uint64_t kChannelInput = 0;
inline constexpr uint64_t kChannelConsole = 1;

// set_stream(): which stream.
inline constexpr uint64_t kStreamInput = 0;
inline constexpr uint64_t kStreamOutput = 1;

// pipe(): the bytes one pipe holds.
inline constexpr uint64_t kPipeCapacity = 4096;

// The exit code of a program ended because it wrote to its standard output while
// that was a pipe nobody reads any more (128 + 13, as SIGPIPE).
inline constexpr int32_t kExitBrokenPipe = 141;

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

// spawn(): arguments besides the path, at most, and the bytes that the path and the
// arguments take together, a NUL for each included: kErrorInvalidArgument beyond.
inline constexpr uint64_t kMaxProgramArguments = 15;
inline constexpr uint64_t kMaxArgumentBytes = 2048;

// spawn() flags. kSpawnForeground hands the caller's keyboard to the new program
// until it ends: kErrorNotForeground if the caller does not have it. Without, the
// program runs in the background: it can write to the console but not read the
// keyboard, and Ctrl+C does not reach it.
inline constexpr uint64_t kSpawnForeground = 1u << 0;

// wait() flags.
inline constexpr uint64_t kWaitNoHang = 1u << 0;

// read_key(): timeouts.
inline constexpr uint64_t kMaxKeyTimeout = 24 * 60 * 60 * 1000;  // a day
inline constexpr uint64_t kWaitForever = ~uint64_t{0};

// The exit codes of programs ended from outside: by Ctrl+C, and by the shell's
// kill or the user library's terminate(). One ended by exception v has 128 + v.
inline constexpr int32_t kExitInterrupted = 130;
inline constexpr int32_t kExitKilled = 143;

// wait(): why a process ended.
enum class ExitReason : uint8_t {
    kExited = 1,      // it called exit()
    kTerminated = 2,  // Ctrl+C, terminate(), the shell's kill
    kFaulted = 3,     // it raised a processor exception, m_vector
};

// wait(): how a process ended. Fixed layout, as ProcessRecord.
struct ExitRecord {
    uint32_t m_pid;
    int32_t m_code;
    uint8_t m_reason;       // ExitReason
    uint8_t m_vector;       // kFaulted: the exception, 0-31; else 0
    uint8_t m_reserved[6];  // 0
    uint64_t m_cpu_time_ms;
};

static_assert(sizeof(ExitRecord) == 24 && offsetof(ExitRecord, m_reason) == 8 &&
                  offsetof(ExitRecord, m_cpu_time_ms) == 16,
              "ExitRecord is ABI: its layout is fixed");

// read_key(): which key. A key this kernel adds later has a new value.
enum class Key : uint8_t {
    kUnknown = 0,
    kCharacter = 1,  // a key that types KeyRecord::m_character
    kEnter = 2,
    kBackspace = 3,
    kTab = 4,
    kEscape = 5,
    kUp = 6,
    kDown = 7,
    kLeft = 8,
    kRight = 9,
    kHome = 10,
    kEnd = 11,
    kPageUp = 12,
    kPageDown = 13,
    kInsert = 14,
    kDelete = 15,
    kF1 = 16,  // F2 to F11 follow
    kF12 = 27,
};

// read_key(): modifier keys held, or on, at the press.
inline constexpr uint8_t kKeyShift = 1u << 0;
inline constexpr uint8_t kKeyCtrl = 1u << 1;
inline constexpr uint8_t kKeyAlt = 1u << 2;
inline constexpr uint8_t kKeyCapsLock = 1u << 3;
inline constexpr uint8_t kKeyNumLock = 1u << 4;

struct KeyRecord {
    uint8_t m_key;          // Key
    char m_character;       // kCharacter: printable ASCII, Shift and Caps Lock applied; else 0
    uint8_t m_modifiers;    // kKeyShift, ...
    uint8_t m_reserved[5];  // 0
};

static_assert(sizeof(KeyRecord) == 8, "KeyRecord is ABI: its size is fixed");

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

// read_directory(): one entry of a directory (ROADMAP 9.8). Fixed layout.
inline constexpr size_t kMaxNameLength = 63;
struct DirRecord {
    uint64_t m_size;        // bytes of a file, entries of a directory
    uint8_t m_type;         // FileType
    uint8_t m_reserved[7];  // 0
    char m_name[kMaxNameLength + 1];  // NUL-terminated
};

static_assert(sizeof(DirRecord) == 80 && offsetof(DirRecord, m_name) == 16,
              "DirRecord is ABI: its layout is fixed");

// pipe(): the two descriptors of a new pipe (ROADMAP 9.8).
struct PipeRecord {
    uint64_t m_read;   // the descriptor to read from
    uint64_t m_write;  // the descriptor to write to
};

static_assert(sizeof(PipeRecord) == 16, "PipeRecord is ABI: its size is fixed");

// ---- Hardware (ROADMAP 10.9) ------------------------------------------------------------------
//
// The values below are the kernel's device registry's (include/sys/hardware.hpp
// names them); a value this kernel adds later is new, an old one keeps its meaning.

// DeviceRecord::m_bus.
enum class DeviceBus : uint8_t { kRoot = 0, kPlatform = 1, kAcpi = 2, kPci = 3, kStorage = 4 };

// DeviceRecord::m_state.
enum class DeviceState : uint8_t {
    kBound = 0,        // a driver handles it
    kNoDriver = 1,     // no driver matches it
    kUnsupported = 2,  // a driver matched, not this variant
    kFailed = 3,       // its driver failed (m_status says why)
    kDetached = 4,     // its driver let it go
    kUnused = 5,       // present, not used by the kernel
    kAbsent = 6,       // not found where it was looked for
};

// DeviceRecord::m_class: 0 unknown, 1 system, 2 bridge, 3 processor, 4 interrupt
// controller, 5 timer, 6 power, 7 storage, 8 network, 9 display, 10 multimedia,
// 11 input, 12 serial port, 13 serial bus (USB, SMBus), 14 memory, 15 other.
inline constexpr uint8_t kDeviceClassCount = 16;

// DeviceRecord::m_interrupt_mode: 0 none, 1 a PIC line of its own, 2 PCI INTx
// (shared line), 3 MSI, 4 MSI-X, 5 a line its driver polls instead.
// DeviceResourceRecord::m_kind: 0 none, 1 I/O ports, 2 memory, 3 IRQ (PIC line),
// 4 MSI vector, 5 PCI bus range.

// DeviceRecord::m_flags.
inline constexpr uint8_t kDeviceCanDetach = 1u << 0;
inline constexpr uint8_t kDeviceCanAttach = 1u << 1;

inline constexpr size_t kMaxDeviceResources = 6;

struct DeviceResourceRecord {
    uint8_t m_kind;
    uint8_t m_reserved[7];  // 0
    uint64_t m_start;       // first port, physical address, line, vector or bus
    uint64_t m_size;        // ports, bytes, 1, 1 or buses
};

// device_info(): one device. Fixed layout; the kernel zeroes it before filling
// it. Physical addresses of device registers are in it (as lspci shows them);
// no kernel address is.
struct DeviceRecord {
    uint32_t m_id;            // 1 is the root; stable until shutdown
    uint32_t m_parent;        // 0 for the root
    uint8_t m_bus;            // DeviceBus
    uint8_t m_class;          // above
    uint8_t m_state;          // DeviceState
    uint8_t m_flags;          // kDeviceCan...
    uint16_t m_vendor;        // PCI functions: IDs, class code, position
    uint16_t m_device;
    uint8_t m_class_code;
    uint8_t m_subclass;
    uint8_t m_prog_if;
    uint8_t m_revision;
    uint8_t m_pci_bus;
    uint8_t m_pci_device;
    uint8_t m_pci_function;
    uint8_t m_interrupt_mode;  // above
    uint8_t m_irq;             // its PIC line, 0xFF if none
    uint8_t m_vector;          // its CPU vector, 0 if none
    uint8_t m_resource_count;
    uint8_t m_reserved[5];     // 0
    uint64_t m_interrupts;     // delivered to its driver since it got the interrupt
    char m_name[16];           // NUL-terminated, as are the other strings
    char m_description[48];
    char m_driver[16];         // empty if it has none
    char m_status[64];         // its driver's account, or why it has none
    DeviceResourceRecord m_resources[kMaxDeviceResources];
};

static_assert(sizeof(DeviceResourceRecord) == 24, "DeviceResourceRecord is ABI");
static_assert(sizeof(DeviceRecord) == 328 && offsetof(DeviceRecord, m_vendor) == 12 &&
                  offsetof(DeviceRecord, m_interrupt_mode) == 23 &&
                  offsetof(DeviceRecord, m_interrupts) == 32 &&
                  offsetof(DeviceRecord, m_name) == 40 &&
                  offsetof(DeviceRecord, m_description) == 56 &&
                  offsetof(DeviceRecord, m_driver) == 104 &&
                  offsetof(DeviceRecord, m_status) == 120 &&
                  offsetof(DeviceRecord, m_resources) == 184,
              "DeviceRecord is ABI: its layout is fixed");

// HardwareRecord::m_flags.
inline constexpr uint32_t kHardwareAcpi = 1u << 0;          // ACPI tables found
inline constexpr uint32_t kHardwareXsdt = 1u << 1;          // through the XSDT
inline constexpr uint32_t kHardwareLocalApic = 1u << 2;     // on, delivering MSI
inline constexpr uint32_t kHardwareX2Apic = 1u << 3;
inline constexpr uint32_t kHardwareAcpiMode = 1u << 4;
inline constexpr uint32_t kHardwareSoftOff = 1u << 5;       // ACPI S5 available
inline constexpr uint32_t kHardwarePowerButton = 1u << 6;
inline constexpr uint32_t kHardwareResetRegister = 1u << 7;
inline constexpr uint32_t kHardwareHpet = 1u << 8;
inline constexpr uint32_t kHardwarePmTimer32 = 1u << 9;
inline constexpr uint32_t kHardwarePmTimer = 1u << 10;
inline constexpr uint32_t kHardwareEcam = 1u << 11;         // PCI through ECAM

// hardware_info(): the machine as a whole. Fixed layout, zeroed, as DeviceRecord.
struct HardwareRecord {
    uint32_t m_flags;              // kHardware...
    uint32_t m_devices;            // in the registry
    uint32_t m_bound;
    uint32_t m_no_driver;
    uint32_t m_failed;             // failed or unsupported
    uint32_t m_drivers;            // in the kernel's driver table
    uint32_t m_cpus;               // processors the MADT lists
    uint32_t m_cpus_enabled;
    uint32_t m_lapic_id;
    uint32_t m_io_apics;
    uint32_t m_msi_vectors_used;
    uint32_t m_msi_vectors_total;
    uint32_t m_pci_functions;
    uint32_t m_pci_buses;
    uint32_t m_pci_bridges;
    uint32_t m_acpi_tables;
    uint32_t m_hpet_period_fs;     // 0 without an HPET
    uint32_t m_pm_timer;           // the ACPI PM timer's count when read
    uint8_t m_acpi_revision;       // the RSDP's: 0 for ACPI 1.0, 2 for 2.0 and later
    uint8_t m_sleep_states;        // bit n: \_Sn found
    uint8_t m_sci_irq;             // 0xFF if none
    uint8_t m_hpet_timers;
    uint16_t m_pm_timer_port;      // 0 if none
    uint8_t m_reserved[2];         // 0
    char m_acpi_oem[8];            // NUL-terminated
    uint64_t m_lapic_base;         // physical
    uint64_t m_ecam_base;          // physical, 0 without ECAM
    uint64_t m_hpet_base;          // physical, 0 without an HPET
    uint64_t m_msi_interrupts;     // delivered through MSI and MSI-X since boot
    uint64_t m_lapic_spurious;
    uint64_t m_sci_count;
    uint64_t m_power_button_presses;
};

static_assert(sizeof(HardwareRecord) == 144 && offsetof(HardwareRecord, m_acpi_revision) == 72 &&
                  offsetof(HardwareRecord, m_acpi_oem) == 80 &&
                  offsetof(HardwareRecord, m_lapic_base) == 88 &&
                  offsetof(HardwareRecord, m_power_button_presses) == 136,
              "HardwareRecord is ABI: its layout is fixed");

// ---- Networking (ROADMAP 12.10) -----------------------------------------------------------------

// socket_open(): types.
inline constexpr uint64_t kSocketUdp = 1;
inline constexpr uint64_t kSocketTcp = 2;
inline constexpr uint64_t kSocketIcmp = 3;

// Sockets one process may have open (kErrorTooManyFiles beyond), and
// socket_listen()'s largest backlog.
inline constexpr uint64_t kMaxSockets = 12;
inline constexpr uint64_t kMaxBacklog = 8;

// socket_send(), socket_receive(): the most bytes one call moves, and the largest
// datagram (one 1500-byte packet: kErrorMessageTooLong beyond).
inline constexpr uint64_t kMaxSocketTransfer = 16384;
inline constexpr uint64_t kMaxDatagram = 1472;

// resolve(): the longest name, without its NUL, and the most addresses.
inline constexpr size_t kMaxHostName = 253;
inline constexpr size_t kMaxResolved = 4;

// socket_receive(): where the data came from. Fixed layout, zeroed.
struct SocketAddressRecord {
    uint32_t m_address;   // host byte order
    uint16_t m_port;      // 0 for ICMP
    uint8_t m_ttl;        // the packet's, UDP and ICMP; 0 for TCP
    uint8_t m_reserved;   // 0
    uint64_t m_time_us;   // time_us() when the kernel took it in; 0 for TCP
};

static_assert(sizeof(SocketAddressRecord) == 16 && offsetof(SocketAddressRecord, m_port) == 4 &&
                  offsetof(SocketAddressRecord, m_ttl) == 6 &&
                  offsetof(SocketAddressRecord, m_time_us) == 8,
              "SocketAddressRecord is ABI: its layout is fixed");

struct ResolveRecord {
    uint32_t m_count;                    // of m_addresses
    uint32_t m_addresses[kMaxResolved];  // host byte order, the server's order
    uint32_t m_reserved;                 // 0
};

static_assert(sizeof(ResolveRecord) == 24 && offsetof(ResolveRecord, m_addresses) == 4,
              "ResolveRecord is ABI: its layout is fixed");

}  // namespace valk::syscall
