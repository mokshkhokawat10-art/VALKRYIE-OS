// The system calls that read the keyboard (ROADMAP 9.7, syscall/abi.hpp): read()
// of kChannelInput, a line the user has edited, and read_key(), a single key.
// Whether the caller has the keyboard, and the waiting, are the console service's
// business (services/services.hpp).

#include <stddef.h>
#include <stdint.h>

#include "calls.hpp"
#include "drivers/keyboard.hpp"
#include "lib/span.hpp"
#include "memory/address.hpp"
#include "memory/address_space.hpp"
#include "memory/user_access.hpp"
#include "memory/vmm.hpp"
#include "process/process_manager.hpp"
#include "services/services.hpp"
#include "sys/console.hpp"
#include "syscall/abi.hpp"

namespace valk::syscall::calls {

namespace {

[[nodiscard]] constexpr bool same_key(Key abi, drivers::Key key) {
    return static_cast<uint8_t>(abi) == static_cast<uint8_t>(key);
}

static_assert(same_key(Key::kUnknown, drivers::Key::kUnknown) &&
                  same_key(Key::kCharacter, drivers::Key::kCharacter) &&
                  same_key(Key::kEnter, drivers::Key::kEnter) &&
                  same_key(Key::kBackspace, drivers::Key::kBackspace) &&
                  same_key(Key::kTab, drivers::Key::kTab) &&
                  same_key(Key::kEscape, drivers::Key::kEscape) &&
                  same_key(Key::kUp, drivers::Key::kUp) &&
                  same_key(Key::kDown, drivers::Key::kDown) &&
                  same_key(Key::kLeft, drivers::Key::kLeft) &&
                  same_key(Key::kRight, drivers::Key::kRight) &&
                  same_key(Key::kHome, drivers::Key::kHome) &&
                  same_key(Key::kEnd, drivers::Key::kEnd) &&
                  same_key(Key::kPageUp, drivers::Key::kPageUp) &&
                  same_key(Key::kPageDown, drivers::Key::kPageDown) &&
                  same_key(Key::kInsert, drivers::Key::kInsert) &&
                  same_key(Key::kDelete, drivers::Key::kDelete) &&
                  same_key(Key::kF1, drivers::Key::kF1) && same_key(Key::kF12, drivers::Key::kF12),
              "the keyboard's key values are the ABI's: a change there needs a table here");
static_assert(kKeyShift == drivers::kModifierShift && kKeyCtrl == drivers::kModifierCtrl &&
                  kKeyAlt == drivers::kModifierAlt && kKeyCapsLock == drivers::kModifierCapsLock &&
                  kKeyNumLock == drivers::kModifierNumLock,
              "the ABI's modifier bits are the keyboard's");
static_assert(kWaitForever == services::kWaitForever);

}  // namespace

int64_t read_input(const Arguments& args) {
    char line[sys::kMaxLine + 1];  // a whole line and its '\n'
    const size_t length = static_cast<size_t>(args[2] < sizeof(line) ? args[2] : sizeof(line));
    const mm::VirtAddr buffer{static_cast<uintptr_t>(args[1])};
    const vmm::AddressSpace& space = proc::current_address_space();
    // Before the keys are taken: a line is read only once.
    if (vmm::check_user_range(space, buffer, length, vmm::kUserAccessWrite) != vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    size_t count = 0;
    if (const sys::Status status =
            services::read_program_line(lib::Span<char>{line, length}, count);
        status != sys::Status::kOk) {
        return error_of(status);
    }
    if (vmm::copy_to_user(space, buffer, {reinterpret_cast<const uint8_t*>(line), count}) !=
        vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    return static_cast<int64_t>(count);
}

int64_t read_key(const Arguments& args) {
    const uint64_t timeout = args[2];
    if (args[1] < sizeof(KeyRecord) || (timeout > kMaxKeyTimeout && timeout != kWaitForever)) {
        return kErrorInvalidArgument;
    }
    const mm::VirtAddr buffer{static_cast<uintptr_t>(args[0])};
    const vmm::AddressSpace& space = proc::current_address_space();
    if (vmm::check_user_range(space, buffer, sizeof(KeyRecord), vmm::kUserAccessWrite) !=
        vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    drivers::KeyEvent event;
    bool pressed = false;
    if (const sys::Status status = services::read_program_key(timeout, event, pressed);
        status != sys::Status::kOk) {
        return error_of(status);
    }
    if (!pressed) {
        return 0;
    }
    KeyRecord record{};
    record.m_key = static_cast<uint8_t>(event.m_key);
    record.m_character = event.m_character;
    record.m_modifiers = event.m_modifiers;
    if (vmm::copy_to_user(space, buffer,
                          {reinterpret_cast<const uint8_t*>(&record), sizeof(record)}) !=
        vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    return static_cast<int64_t>(sizeof(record));
}

}  // namespace valk::syscall::calls
