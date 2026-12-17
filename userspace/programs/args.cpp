// args (ROADMAP 9.7.2): shows the arguments it was started with. Its exit code
// is how many there are after its own path, so whoever started it (the shell,
// launcher) sees a number that came from the command line.

#include "user/ulib.hpp"

using namespace valk;

int main() {
    ulib::println("args: argc is %d", ulib::argc());
    for (int i = 0; i < ulib::argc(); ++i) {
        ulib::println("args:   arg(%d) = \"%s\"", i, ulib::arg(i));
    }
    ulib::require(ulib::arg(ulib::argc()) == nullptr && ulib::arg(-1) == nullptr,
                  "there is nothing outside the list");
    return ulib::argc() - 1;
}
