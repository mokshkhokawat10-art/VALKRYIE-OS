// exit (ROADMAP 8.5B): controlled process termination. exit(42) from a
// function below main(): the process ends there with exit code 42, which the
// kernel's runner checks, and main() never gets to return.

#include <stdint.h>

#include "user/ulib.hpp"

using namespace valk;

namespace {

[[noreturn]] void finish(int32_t code) {
    ulib::println("exit: calling exit(%d) from a function below main(); main() does not return",
                  code);
    ulib::exit(code);
}

}  // namespace

int main() {
    finish(42);
}
