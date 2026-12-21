// Hardware information (ROADMAP 10.9, include/user/hardware.hpp).

#include "user/hardware.hpp"

#include <stddef.h>
#include <stdint.h>

#include "syscall/abi.hpp"
#include "user/result.hpp"
#include "user/syscall.hpp"

namespace valk::ulib {

Result<bool> device_info(size_t index, syscall::DeviceRecord& out) {
    // The kernel fills `out` once it has checked that its pages are this
    // program's and writable; the call is opaque to the compiler, which reads
    // the record anew after it.
    const int64_t raw = raw_syscall(syscall::Number::kDeviceInfo, index,
                                    reinterpret_cast<uintptr_t>(&out), sizeof(out));
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    if (raw == 0) {
        return false;
    }
    if (static_cast<uint64_t>(raw) != sizeof(out)) {
        return Error::kBadResult;
    }
    return true;
}

Result<Done> hardware_info(syscall::HardwareRecord& out) {
    const int64_t raw = raw_syscall(syscall::Number::kHardwareInfo,
                                    reinterpret_cast<uintptr_t>(&out), sizeof(out));
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    if (static_cast<uint64_t>(raw) != sizeof(out)) {
        return Error::kBadResult;
    }
    return Done{};
}

}  // namespace valk::ulib
