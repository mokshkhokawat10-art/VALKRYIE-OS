// The ring-3 applications in the kernel image (ROADMAP 8.5B,
// process/user_apps.hpp). The table is user_apps.asm's.

#include "process/user_apps.hpp"

#include <stddef.h>
#include <stdint.h>

#include "core/assert.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"
#include "process/user_mode.hpp"

namespace valk::user {

// One record of user_apps.asm's table: four quadwords, which its APPS macro
// writes in this order.
struct AppRecord {
    const char* m_name;
    uint64_t m_name_length;
    const uint8_t* m_image;
    uint64_t m_image_size;
};

static_assert(sizeof(AppRecord) == 32, "user_apps.asm writes records of four quadwords");

}  // namespace valk::user

extern "C" {
extern const valk::user::AppRecord user_app_records[];
extern const uint64_t user_app_count;
}

namespace valk::user {

size_t app_count() {
    return user_app_count;
}

App app_at(size_t index) {
    VALK_ASSERT(index < user_app_count, "user: no such application");
    const AppRecord& record = user_app_records[index];
    return App{lib::StringView{record.m_name, record.m_name_length},
               lib::Span<const uint8_t>{record.m_image, record.m_image_size}};
}

bool find_app(lib::StringView name, App& found) {
    for (size_t i = 0; i < app_count(); ++i) {
        if (const App app = app_at(i); app.m_name == name) {
            found = app;
            return true;
        }
    }
    return false;
}

proc::Status spawn_app(const App& app, proc::ProcessId& pid, sched::ThreadId& thread,
                       const proc::SpawnOptions& options) {
    // linker/user.ld puts crt0's _start at the binary's first byte.
    const FlatProgram program{app.m_name, app.m_image, 0};
    return spawn_flat(program, pid, thread, options);
}

}  // namespace valk::user
