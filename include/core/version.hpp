#pragma once

// The kernel's name and version: the boot banner and sys::version() (ROADMAP
// 5.3) both print these.

#include "lib/string_view.hpp"

namespace valk::core {

inline constexpr lib::StringView kOsName = "VALKRYIE OS";
inline constexpr lib::StringView kOsVersion = "0.1.0";

}  // namespace valk::core
