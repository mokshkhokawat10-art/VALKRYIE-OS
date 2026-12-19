#pragma once

// System Information (ROADMAP 9.8): a graphical application in
// userspace/systeminfo/ that shows the kernel's version and build, the processor,
// memory, the display, the block devices and mounted file systems, and the
// threads, refreshed once a second. It uses only the system service API.

namespace valk::systeminfo {

// The thread entry: opens a window and runs until it is closed. `arg` is unused.
void main(void* arg);

}  // namespace valk::systeminfo
