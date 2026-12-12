#pragma once

// "About VALKRYIE OS" (ROADMAP 6.7): a small graphical application in
// userspace/about/ that shows the system's name, version, architecture and
// build, with an OK button. It uses only the system service API (include/sys/).

namespace valk::about {

// The thread entry: opens a window and runs until it is closed. `arg` is unused.
void main(void* arg);

}  // namespace valk::about
