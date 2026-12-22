// httpget (ROADMAP 12.10): fetches a page over HTTP/1.0 (no TLS) and prints it.
//
//     httpget [-q] <host> [path] [port]       -q: the status line and the size only
//
// Exit status 0 for a 2xx answer, 1 for any other or a failure, 2 for a usage error.

#include "user/ulib.hpp"

using namespace valk;

namespace {

constinit char buffer[4096] = {};

int failed(const char* what, ulib::Error error) {
    ulib::println("httpget: %s: %s", what, ulib::error_name(error));
    return 1;
}

// The buffer's text, the carriage returns of its line ends left out.
[[nodiscard]] bool print_text(size_t size) {
    size_t kept = 0;
    for (size_t i = 0; i < size; ++i) {
        if (buffer[i] != '\r') {
            buffer[kept++] = buffer[i];
        }
    }
    return ulib::write(lib::StringView{buffer, kept}).ok();
}

}  // namespace

int main() {
    int at = 1;
    const bool quiet = at < ulib::argc() && lib::StringView{ulib::arg(at)} == "-q";
    at += quiet ? 1 : 0;
    const int words = ulib::argc() - at;
    uint64_t port = 80;
    if (words < 1 || words > 3 ||
        (words == 3 &&
         (!ulib::parse_unsigned(ulib::arg(at + 2), port) || port == 0 || port > 65535))) {
        ulib::println("usage: httpget [-q] <host> [path] [port]");
        return 2;
    }
    const char* const host = ulib::arg(at);
    const char* const path = words > 1 ? ulib::arg(at + 1) : "/";
    const ulib::Result<uint32_t> address = ulib::resolve_one(host, 6000);
    if (!address.ok()) {
        return failed(host, address.error());
    }
    const ulib::Result<ulib::Socket> opened = ulib::socket(ulib::SocketType::kTcp);
    if (!opened.ok()) {
        return failed("socket", opened.error());
    }
    const ulib::Socket socket = opened.value();
    const uint64_t start = ulib::time_us();
    if (const auto connected =
            ulib::connect(socket, {address.value(), static_cast<uint16_t>(port)}, 8000);
        !connected.ok()) {
        return failed(host, connected.error());
    }
    const lib::StringView parts[] = {"GET ", path, " HTTP/1.0\r\nHost: ", host,
                                     "\r\nUser-Agent: httpget\r\nConnection: close\r\n\r\n"};
    for (const lib::StringView part : parts) {
        if (const auto sent = ulib::send_all(socket, part); !sent.ok()) {
            return failed("send", sent.error());
        }
    }
    size_t total = 0;
    char status[80] = {};
    size_t status_size = 0;
    bool status_done = false;
    for (;;) {
        const ulib::Result<size_t> got = ulib::receive(socket, buffer, sizeof(buffer), 10'000);
        if (!got.ok()) {
            return failed("receive", got.error());
        }
        if (got.value() == 0) {
            break;
        }
        for (size_t i = 0; i < got.value() && !status_done; ++i) {
            status_done = buffer[i] == '\r' || buffer[i] == '\n';
            if (!status_done && status_size < sizeof(status)) {
                status[status_size++] = buffer[i];
            }
        }
        total += got.value();
        if (!quiet && !print_text(got.value())) {
            return 1;
        }
    }
    static_cast<void>(ulib::close_socket(socket));
    const uint64_t ms = (ulib::time_us() - start) / 1000;
    ulib::println("%shttpget: %s; %u bytes in %u ms", quiet ? "" : "\n",
                  lib::StringView{status, status_size}, total, ms);
    // "HTTP/1.x 2yz"
    return status_size >= 12 && status[9] == '2' ? 0 : 1;
}
