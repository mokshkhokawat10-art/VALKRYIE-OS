#pragma once

// The Network Manager (ROADMAP 12.11): a desktop application. The interfaces
// (lo, eth0, ...) on the left; on the right, by tab, the selected one's addresses,
// link, DHCP lease and traffic, the ARP and DNS caches, the sockets, or the stack's
// counters. Below, the tools: ping a host, look a name up in DNS, or diagnose the
// network step by step. The toolbar renews the DHCP lease and switches an interface
// off and on. It uses the system service API only (include/sys/net.hpp).

namespace valk::netmgr {

// The application's thread entry, for the desktop's and the shell's tables.
void main(void* argument);

}  // namespace valk::netmgr
