#pragma once

// Applications (ROADMAP 9.8): the application launcher, a graphical application
// in userspace/applications/. It lists the desktop applications and the ring-3
// programs in /bin, and starts the selected one, a /bin program with the
// arguments typed into its field. Programs run in the background, with their
// output in the Terminal window; the launcher shows how each one ended. It uses
// only the system service API.

namespace valk::applications {

// The thread entry: opens a window and runs until it is closed. `arg` is unused.
void main(void* arg);

}  // namespace valk::applications
