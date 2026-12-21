#pragma once

// The Device Manager (ROADMAP 10.10): a graphical application in
// userspace/hardware/ that shows the kernel's device tree, each device's driver,
// state, interrupt and resources, live interrupt counters, and lets a driver
// that supports it let go of its device or take it again. It uses only the
// system service API (sys/hardware.hpp, sys/gui.hpp).

namespace valk::hardware {

// The thread entry: opens the window and runs until it is closed. One window at
// a time: a second start returns at once. `arg` is unused.
void main(void* arg);

}  // namespace valk::hardware
