#pragma once

// The System Monitor (ROADMAP 6.7, ARCHITECTURE.md §9, §10): a graphical
// application in userspace/monitor/, started from the desktop as a kernel
// thread, one window per instance. It shows the CPU load with its recent
// history, memory and kernel heap use, and the threads, refreshed twice a
// second. It uses only the system service API (include/sys/).

namespace valk::monitor {

// The thread entry: opens a window and runs until it is closed. `arg` is unused.
void main(void* arg);

}  // namespace valk::monitor
