#pragma once

// Ring-3 applications (ROADMAP 8.5B, ARCHITECTURE.md §9): programs written in
// C++ against the user-space library (include/user/, userspace/lib/), one
// source file each in userspace/apps/. The user-space build links each into a
// flat binary (linker/user.ld), and the kernel build embeds the binaries in the
// kernel image (kernel/process/user_apps.asm). Until there are a file system
// on disk and an ELF loader, this is how the kernel finds an application: by
// name, in its own image. spawn_app() starts one with spawn_flat(), entry at
// offset 0.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"

namespace valk::user {

// An application in the kernel image: its name, which its process gets too,
// and its flat binary.
struct App {
    lib::StringView m_name;
    lib::Span<const uint8_t> m_image;
};

// The number of applications in the kernel image.
[[nodiscard]] size_t app_count();

// Application `index`. Precondition: index < app_count().
[[nodiscard]] App app_at(size_t index);

// The application called `name` into `found`; false if the image has none.
[[nodiscard]] bool find_app(lib::StringView name, App& found);

// A new process running `app` in ring 3, a child of the calling thread's
// process; the results as spawn_flat(). After user::init() and sched::init().
[[nodiscard]] proc::Status spawn_app(const App& app, proc::ProcessId& pid, sched::ThreadId& thread,
                                     const proc::SpawnOptions& options = {});

}  // namespace valk::user
