// filewriter (ROADMAP 9.6): creates, fills and empties a file for ever, so that
// the runner (kernel/syscall/file_demos.cpp) terminates it in the middle of a
// file operation, most likely inside the FAT32 driver. Nothing it does may be
// left half-done on the volume.

#include <stddef.h>
#include <stdint.h>

#include "user/ulib.hpp"

using namespace valk;

namespace {

constinit uint8_t g_block[4096] = {};

}  // namespace

int main() {
    for (uint8_t& byte : g_block) {
        byte = 'W';
    }
    for (;;) {
        const ulib::Result<ulib::FileDescriptor> file =
            ulib::open("/mnt/ata0p1/WRITER.BIN",
                       ulib::kOpenWrite | ulib::kOpenCreate | ulib::kOpenTruncate);
        ulib::require(file.ok(), "the file opens");
        for (int i = 0; i < 8; ++i) {
            ulib::require(ulib::write(file.value(), g_block, sizeof(g_block)).ok(),
                          "4 KiB are written");
        }
        ulib::require(ulib::close(file.value()).ok(), "the file closes");
    }
}
