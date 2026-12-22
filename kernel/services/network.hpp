#pragma once

// The network services' part in a process's end (kernel/services/ only).

#include "process/process.hpp"

namespace valk::services::network {

// Process `pid` has ended: its sockets are closed, and a probe that ran in it is over.
void forget(proc::ProcessId pid);

}  // namespace valk::services::network
