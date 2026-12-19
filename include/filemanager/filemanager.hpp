#pragma once

// The File Manager (ROADMAP 9.8): a graphical application in userspace/filemanager/
// that browses the VFS (the initrd, /mnt/<device> FAT32 volumes), shows a preview
// of the selected file, and creates, renames and deletes files and folders. It
// uses only the system service API (include/sys/). One window at a time: its
// state is static, too large for a kernel thread's stack.

namespace valk::filemanager {

// The thread entry: opens the window and runs until it is closed. `arg` is unused.
void main(void* arg);

}  // namespace valk::filemanager
