// Negative test fixture for `make check-x86_64` (tests/boot/boot_test.sh).
// Storing a pointer in a uint32_t compiles in the 32-bit kernel, where both are
// 32 bits wide, but would drop the upper half of an x86_64 address. The x86_64
// flags must reject it. Never part of the kernel or of the positive checks.

#include <stdint.h>

uint32_t pointer_as_uint32(const void* pointer);

uint32_t pointer_as_uint32(const void* pointer) {
    return reinterpret_cast<uint32_t>(pointer);
}
