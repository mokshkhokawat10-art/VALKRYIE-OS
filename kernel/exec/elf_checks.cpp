// Compile-time checks of the ELF parser (ROADMAP 8.6, include/exec/elf.hpp).
// Compiled with the kernel by `make`, so they hold in every build; the object
// holds no code. Each check builds a small ELF64 image in a constexpr array,
// changes one field and compares parse()'s verdict with the expected one.

#include <stddef.h>
#include <stdint.h>

#include "exec/elf.hpp"
#include "exec/loader.hpp"
#include "lib/span.hpp"

namespace valk::exec {

namespace {

using elf::Status;

// A file of three program headers: text (R X) at 0x400000, data (R W) at
// 0x402000 with a .bss, and PT_GNU_STACK (R W); entry 0x400010.
constexpr size_t kTable = elf::kHeaderSize;
constexpr size_t kEntries = 3;
constexpr size_t kTextOffset = 0x1000;
constexpr size_t kDataOffset = 0x1100;
constexpr size_t kFileSize = 0x1200;

struct File {
    uint8_t m_bytes[kFileSize] = {};

    constexpr void put(size_t offset, uint64_t value, size_t size) {
        for (size_t i = 0; i < size; ++i) {
            m_bytes[offset + i] = static_cast<uint8_t>(value >> (8 * i));
        }
    }
    constexpr void program_header(size_t index, uint32_t type, uint32_t flags, uint64_t offset,
                                  uint64_t vaddr, uint64_t filesz, uint64_t memsz,
                                  uint64_t align) {
        const size_t at = kTable + index * elf::kProgramHeaderSize;
        put(at + elf::kOffPType, type, 4);
        put(at + elf::kOffPFlags, flags, 4);
        put(at + elf::kOffPOffset, offset, 8);
        put(at + elf::kOffPVaddr, vaddr, 8);
        put(at + elf::kOffPFilesz, filesz, 8);
        put(at + elf::kOffPMemsz, memsz, 8);
        put(at + elf::kOffPAlign, align, 8);
    }
};

constexpr File good_file() {
    File file;
    file.m_bytes[0] = elf::kMagic0;
    file.m_bytes[1] = elf::kMagic1;
    file.m_bytes[2] = elf::kMagic2;
    file.m_bytes[3] = elf::kMagic3;
    file.m_bytes[elf::kIdentClass] = elf::kClass64;
    file.m_bytes[elf::kIdentData] = elf::kDataLittle;
    file.m_bytes[elf::kIdentVersion] = elf::kVersionCurrent;
    file.m_bytes[elf::kIdentOsAbi] = elf::kOsAbiSystemV;
    file.put(elf::kOffType, elf::kTypeExecutable, 2);
    file.put(elf::kOffMachine, elf::kMachineX86_64, 2);
    file.put(elf::kOffVersion, elf::kVersionCurrent, 4);
    file.put(elf::kOffEntry, 0x400010, 8);
    file.put(elf::kOffPhoff, kTable, 8);
    file.put(elf::kOffEhsize, elf::kHeaderSize, 2);
    file.put(elf::kOffPhentsize, elf::kProgramHeaderSize, 2);
    file.put(elf::kOffPhnum, kEntries, 2);
    file.program_header(0, elf::kSegmentLoad, elf::kFlagRead | elf::kFlagExecute, kTextOffset,
                        0x400000 + (kTextOffset & 0xFFF), 0x100, 0x100, 0x1000);
    file.program_header(1, elf::kSegmentLoad, elf::kFlagRead | elf::kFlagWrite, kDataOffset,
                        0x402000 + (kDataOffset & 0xFFF), 0x80, 0x3000, 0x1000);
    file.program_header(2, elf::kSegmentGnuStack, elf::kFlagRead | elf::kFlagWrite, 0, 0, 0, 0,
                        16);
    return file;
}

constexpr elf::Limits kTestLimits{kSegmentBase, kSegmentLimit, kMaxImagePages};

constexpr Status parse_file(const File& file, size_t size = kFileSize) {
    elf::Image image;
    return elf::parse(lib::Span<const uint8_t>{file.m_bytes, size}, kTestLimits, image);
}

// The good file with one change.
enum class Change {
    kNone,
    kMagic,
    kClass,
    kData,
    kOsAbi,
    kTypeDyn,
    kMachine,
    kPhnumZero,
    kInterp,
    kTls,
    kExecStack,
    kWriteExec,
    kKernelAddress,
    kBelowBase,
    kIntoGuard,
    kFilesz,
    kOffset,
    kAlign,
    kOrder,
    kSamePage,
    kHuge,
    kEntry,
    kEntryInData,
    kNoLoad,
    kEmptyLoad,
    kEmptyLoadWithFileBytes,
};

constexpr Status parse_changed(Change change) {
    File file = good_file();
    const size_t text = kTable;
    const size_t data = kTable + elf::kProgramHeaderSize;
    switch (change) {
    case Change::kNone:
        break;
    case Change::kMagic:
        file.m_bytes[1] = 'X';
        break;
    case Change::kClass:
        file.m_bytes[elf::kIdentClass] = 1;
        break;
    case Change::kData:
        file.m_bytes[elf::kIdentData] = 2;
        break;
    case Change::kOsAbi:
        file.m_bytes[elf::kIdentOsAbi] = 3;
        break;
    case Change::kTypeDyn:
        file.put(elf::kOffType, elf::kTypeShared, 2);
        break;
    case Change::kMachine:
        file.put(elf::kOffMachine, 3, 2);
        break;
    case Change::kPhnumZero:
        file.put(elf::kOffPhnum, 0, 2);
        break;
    case Change::kInterp:
        file.put(data + elf::kOffPType, elf::kSegmentInterp, 4);
        break;
    case Change::kTls:
        file.put(data + elf::kOffPType, elf::kSegmentTls, 4);
        break;
    case Change::kExecStack:
        file.put(kTable + 2 * elf::kProgramHeaderSize + elf::kOffPFlags, elf::kFlagExecute, 4);
        break;
    case Change::kWriteExec:
        file.put(text + elf::kOffPFlags, elf::kFlagRead | elf::kFlagWrite | elf::kFlagExecute, 4);
        break;
    case Change::kKernelAddress:
        file.put(text + elf::kOffPVaddr, 0xFFFF'FFFF'8000'0000, 8);
        break;
    case Change::kBelowBase:
        file.put(text + elf::kOffPVaddr, 0x1000, 8);
        break;
    case Change::kIntoGuard:
        file.put(data + elf::kOffPVaddr, kSegmentLimit - 0x1000 + (kDataOffset & 0xFFF), 8);
        break;
    case Change::kFilesz:
        file.put(data + elf::kOffPFilesz, 0x3001, 8);
        break;
    case Change::kOffset:
        file.put(data + elf::kOffPOffset, kFileSize - 0x10 + (kDataOffset & 0xF), 8);
        break;
    case Change::kAlign:
        file.put(text + elf::kOffPVaddr, 0x400008, 8);  // offset 0x1000: not congruent
        break;
    case Change::kOrder:
        file.put(text + elf::kOffPVaddr, 0x500000, 8);  // the text now above the data
        break;
    case Change::kSamePage:
        file.put(data + elf::kOffPVaddr, 0x400000 + (kDataOffset & 0xFFF), 8);
        break;
    case Change::kHuge:
        file.put(data + elf::kOffPMemsz, (kMaxImagePages + 1) * elf::kPageSize, 8);
        break;
    case Change::kEntry:
        file.put(elf::kOffEntry, 0x400100, 8);  // one past the text
        break;
    case Change::kEntryInData:
        file.put(elf::kOffEntry, 0x402100, 8);
        break;
    case Change::kEmptyLoad:  // what GNU ld emits for an empty PHDRS segment
        file.program_header(1, elf::kSegmentLoad, elf::kFlagRead | elf::kFlagWrite, 0x120, 0, 0, 0,
                            0x1000);
        break;
    case Change::kEmptyLoadWithFileBytes:
        file.program_header(1, elf::kSegmentLoad, elf::kFlagRead | elf::kFlagWrite, 0x120, 0, 1, 0,
                            0x1000);
        break;
    case Change::kNoLoad:
        file.put(text + elf::kOffPType, elf::kSegmentNote, 4);
        file.put(data + elf::kOffPType, elf::kSegmentNote, 4);
        break;
    }
    return parse_file(file);
}

static_assert(parse_changed(Change::kNone) == Status::kOk, "a good executable is accepted");
static_assert(parse_file(good_file(), elf::kHeaderSize - 1) == Status::kTooSmall);
static_assert(parse_file(good_file(), kTable + 2 * elf::kProgramHeaderSize) ==
                  Status::kBadProgramHeaders,
              "a program-header table cut short");
static_assert(parse_changed(Change::kMagic) == Status::kNotElf);
static_assert(parse_changed(Change::kClass) == Status::kNot64Bit);
static_assert(parse_changed(Change::kData) == Status::kNotLittleEndian);
static_assert(parse_changed(Change::kOsAbi) == Status::kUnsupportedAbi);
static_assert(parse_changed(Change::kTypeDyn) == Status::kNotExecutable, "no PIE");
static_assert(parse_changed(Change::kMachine) == Status::kWrongMachine);
static_assert(parse_changed(Change::kPhnumZero) == Status::kBadProgramHeaders);
static_assert(parse_changed(Change::kInterp) == Status::kDynamic, "no dynamic linking");
static_assert(parse_changed(Change::kTls) == Status::kUnsupportedSegment);
static_assert(parse_changed(Change::kExecStack) == Status::kExecutableStack);
static_assert(parse_changed(Change::kWriteExec) == Status::kWritableExecutable, "W^X");
static_assert(parse_changed(Change::kKernelAddress) == Status::kBadAddress, "no kernel half");
static_assert(parse_changed(Change::kBelowBase) == Status::kBadAddress, "no null page");
static_assert(parse_changed(Change::kIntoGuard) == Status::kBadAddress, "the stack guard stays");
static_assert(parse_changed(Change::kFilesz) == Status::kBadSegmentSize, "filesz <= memsz");
static_assert(parse_changed(Change::kOffset) == Status::kBadSegmentSize, "file bytes in the file");
static_assert(parse_changed(Change::kAlign) == Status::kBadAlignment, "vaddr = offset mod align");
static_assert(parse_changed(Change::kOrder) == Status::kOverlap, "ascending order");
static_assert(parse_changed(Change::kSamePage) == Status::kOverlap, "a page per segment");
static_assert(parse_changed(Change::kHuge) == Status::kImageTooLarge);
static_assert(parse_changed(Change::kEntry) == Status::kBadEntry);
static_assert(parse_changed(Change::kEntryInData) == Status::kBadEntry, "entry in code only");
static_assert(parse_changed(Change::kNoLoad) == Status::kNoLoadSegment);
static_assert(parse_changed(Change::kEmptyLoad) == Status::kOk,
              "an empty PT_LOAD at address 0 loads nothing and is ignored");
static_assert(parse_changed(Change::kEmptyLoadWithFileBytes) == Status::kBadSegmentSize);

// The plan of the good file.
constexpr elf::Image good_image() {
    const File file = good_file();
    elf::Image image;
    static_cast<void>(
        elf::parse(lib::Span<const uint8_t>{file.m_bytes, kFileSize}, kTestLimits, image));
    return image;
}
static_assert(good_image().m_segment_count == 2 && good_image().m_entry == 0x400010);
static_assert(good_image().m_segments[0].page_start() == 0x400000 &&
                  good_image().m_segments[0].page_end() == 0x401000,
              "text: one page");
static_assert(good_image().m_segments[1].page_start() == 0x402000 &&
                  good_image().m_segments[1].page_end() == 0x406000 &&
                  good_image().m_segments[1].m_filesz == 0x80,
              "data and .bss: 0x80 bytes from the file, the rest zero, four pages");
static_assert(good_image().m_pages == 5);

}  // namespace

}  // namespace valk::exec
