#pragma once

// The VFS's status codes as the service API's, for the services that reach the
// file system other than through sys/fs.hpp (file_service.cpp).

#include "fs/node.hpp"
#include "sys/types.hpp"

namespace valk::sys::detail {

[[nodiscard]] Status status_of(fs::Status status);

}  // namespace valk::sys::detail
