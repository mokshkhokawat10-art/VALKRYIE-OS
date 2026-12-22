// nslookup (ROADMAP 12.10): the IPv4 addresses of host names, from the kernel's
// DNS resolver (or its cache).
//
//     nslookup <name>...
//
// Exit status 0 if every name has an address, 1 if one has none, 2 without names.

#include "user/ulib.hpp"

using namespace valk;

int main() {
    if (ulib::argc() < 2) {
        ulib::println("usage: nslookup <name>...");
        return 2;
    }
    int status = 0;
    for (int i = 1; i < ulib::argc(); ++i) {
        const uint64_t start = ulib::time_us();
        const ulib::Result<ulib::Addresses> found = ulib::resolve(ulib::arg(i), 6000);
        const uint64_t took = ulib::time_us() - start;
        if (!found.ok()) {
            ulib::println("%s: %s", ulib::arg(i), ulib::error_name(found.error()));
            status = 1;
            continue;
        }
        for (size_t a = 0; a < found.value().m_count; ++a) {
            ulib::println("%s has address %s", ulib::arg(i),
                          lib::format_ipv4(found.value().m_list[a]).view());
        }
        ulib::println("  (%u.%03u ms)", took / 1000, took % 1000);
    }
    return status;
}
