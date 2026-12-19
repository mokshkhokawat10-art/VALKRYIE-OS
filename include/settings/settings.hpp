#pragma once

// Settings (ROADMAP 9.8): a graphical application in userspace/settings/ with the
// basic system settings: the desktop's wallpaper (four presets, applied at
// once), what the display and keyboard are, and restart and shut down, each
// confirmed by a second click. Nothing is saved across a restart. It uses only
// the system service API.

namespace valk::settings {

// The thread entry: opens a window and runs until it is closed. `arg` is unused.
void main(void* arg);

}  // namespace valk::settings
