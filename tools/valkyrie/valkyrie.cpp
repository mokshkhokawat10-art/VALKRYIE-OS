// valkyrie: boots an existing VALKRYIE OS ISO in QEMU.
//
//   valkyrie boot bios|uefi [--fullscreen] [--iso <path>]
//
// A host program (Linux, hosted C++20), not part of the operating system. It
// writes nothing: the ISO is attached as a read-only CD-ROM, no disk image is
// attached or created, and UEFI's variable store is a throw-away snapshot of
// the system's OVMF file. QEMU gets its arguments directly, never through a
// shell, and replaces this process, so closing its window, Ctrl+C, its error
// messages and its exit status all work as if it had been started by hand.

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <unistd.h>

namespace {

namespace fs = std::filesystem;

constexpr const char* kQemu = "qemu-system-x86_64";

constexpr int kExitError = 1;
constexpr int kExitUsage = 2;

constexpr std::string_view kUsage =
    "usage: valkyrie boot bios|uefi [--fullscreen] [--iso <path>]\n"
    "\n"
    "  bios          boot with QEMU's BIOS (SeaBIOS)\n"
    "  uefi          boot with the installed OVMF firmware\n"
    "  --fullscreen  start QEMU full screen (Ctrl+Alt+F leaves it)\n"
    "  --iso <path>  boot this ISO instead of the project's\n"
    "\n"
    "Without --iso: the newest release ISO in build/release/, else build/valkryie.iso.\n"
    "Close the QEMU window, or press Ctrl+C here, to stop the machine.\n";

struct Options {
    bool m_uefi = false;
    bool m_fullscreen = false;
    std::optional<fs::path> m_iso;
};

// The OVMF code and its matching variable store.
struct Firmware {
    const char* m_code;
    const char* m_vars;
};

constexpr std::array kFirmware = {
    Firmware{"/usr/share/OVMF/OVMF_CODE_4M.fd", "/usr/share/OVMF/OVMF_VARS_4M.fd"},
    Firmware{"/usr/share/OVMF/OVMF_CODE.fd", "/usr/share/OVMF/OVMF_VARS.fd"},
};

void error(const std::string& message) {
    std::cerr << "valkyrie: error: " << message << '\n';
}

[[nodiscard]] bool parse(const std::vector<std::string_view>& args, Options& out) {
    if (args.size() < 2 || args[0] != "boot" || (args[1] != "bios" && args[1] != "uefi")) {
        return false;
    }
    out.m_uefi = args[1] == "uefi";
    for (std::size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--fullscreen") {
            out.m_fullscreen = true;
        } else if (args[i] == "--iso" && i + 1 < args.size() && !args[i + 1].empty()) {
            out.m_iso = args[++i];
        } else {
            error("unexpected or incomplete argument '" + std::string{args[i]} + "'");
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool readable_file(const fs::path& path) {
    std::error_code ec;
    return fs::is_regular_file(path, ec) && ::access(path.c_str(), R_OK) == 0;
}

// The executable called `name` in $PATH.
[[nodiscard]] std::optional<fs::path> find_program(const std::string& name) {
    const char* const variable = std::getenv("PATH");
    std::string_view rest = variable != nullptr ? variable : "";
    while (!rest.empty()) {
        const std::size_t end = rest.find(':');
        const fs::path directory{rest.substr(0, end)};
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        const fs::path candidate = directory / name;
        std::error_code ec;
        if (directory.is_absolute() && fs::is_regular_file(candidate, ec) &&
            ::access(candidate.c_str(), X_OK) == 0) {
            return candidate;
        }
    }
    return std::nullopt;
}

// The VALKRYIE source tree that contains `start`, if any.
[[nodiscard]] std::optional<fs::path> project_root(fs::path start) {
    std::error_code ec;
    for (;; start = start.parent_path()) {
        if (fs::exists(start / "linker/kernel.ld", ec) && fs::exists(start / "boot/grub.cfg", ec)) {
            return start;
        }
        if (start == start.parent_path()) {
            return std::nullopt;
        }
    }
}

// The project's ISO: the highest version in build/release/valkryie-<version>-x86_64/
// (scripts/release.sh), else the one `make iso` built.
[[nodiscard]] std::optional<fs::path> project_iso(const fs::path& root) {
    std::vector<fs::path> releases;
    std::error_code ec;
    for (fs::directory_iterator it{root / "build/release", ec}, end; !ec && it != end;
         it.increment(ec)) {
        const std::string name = it->path().filename().string();
        const fs::path iso = it->path() / (name + ".iso");
        if (name.starts_with("valkryie-") && readable_file(iso)) {
            releases.push_back(iso);
        }
    }
    if (!releases.empty()) {
        return *std::ranges::max_element(releases, [](const fs::path& a, const fs::path& b) {
            return ::strverscmp(a.c_str(), b.c_str()) < 0;
        });
    }
    const fs::path development = root / "build/valkryie.iso";
    return readable_file(development) ? std::optional{development} : std::nullopt;
}

// From the source tree of this executable (symbolic links resolved, so an
// installed link still finds it), else that of the current directory.
[[nodiscard]] std::optional<fs::path> find_iso() {
    std::error_code ec;
    const fs::path executable = fs::read_symlink("/proc/self/exe", ec);
    for (const fs::path& start : {executable.parent_path(), fs::current_path(ec)}) {
        if (start.empty()) {
            continue;
        }
        if (const auto root = project_root(start)) {
            if (const auto iso = project_iso(*root)) {
                return iso;
            }
        }
    }
    return std::nullopt;
}

// Whether the file has an ISO 9660 volume descriptor.
[[nodiscard]] bool is_iso(const fs::path& path) {
    std::ifstream file{path, std::ios::binary};
    std::array<char, 5> id{};
    return file.seekg(16 * 2048 + 1) && file.read(id.data(), id.size()) &&
           std::string_view{id.data(), id.size()} == "CD001";
}

[[nodiscard]] const Firmware* find_firmware() {
    const auto* const found = std::ranges::find_if(kFirmware, [](const Firmware& f) {
        return readable_file(f.m_code) && readable_file(f.m_vars);
    });
    return found != kFirmware.end() ? found : nullptr;
}

int boot(const Options& options) {
    const auto qemu = find_program(kQemu);
    if (!qemu) {
        error(std::string{kQemu} + " not found in PATH (Ubuntu package: qemu-system-x86)");
        return kExitError;
    }

    const auto found = options.m_iso ? options.m_iso : find_iso();
    if (!found) {
        error("no VALKRYIE ISO in build/release/ or build/; build one with 'make iso' or "
              "'make release', or give one with --iso <path>");
        return kExitError;
    }
    if (!readable_file(*found)) {
        error("cannot read the ISO '" + found->string() + "'");
        return kExitError;
    }
    if (!is_iso(*found)) {
        error("'" + found->string() + "' is not an ISO image");
        return kExitError;
    }
    // Absolute: a relative name with a ':' or a leading '-' would mean
    // something else to QEMU.
    const fs::path iso = fs::canonical(*found);

    // The configuration of `make run` and `make run-uefi`, without their
    // -no-shutdown and -no-reboot: a shutdown inside VALKRYIE closes QEMU, and
    // a reboot reboots.
    std::vector<std::string> args{*qemu,    "-cdrom", iso, "-cpu",   "qemu64",
                                  "-m",     "256M",   "-serial", "stdio"};
    if (options.m_uefi) {
        const Firmware* const firmware = find_firmware();
        if (firmware == nullptr) {
            error(std::string{"no OVMF firmware for UEFI at "} + kFirmware[0].m_code +
                  " (Ubuntu package: ovmf)");
            return kExitError;
        }
        args.insert(args.end(),
                    {"-drive", std::string{"if=pflash,format=raw,unit=0,readonly=on,file="} +
                                   firmware->m_code,
                     // snapshot=on: UEFI's changes go to a temporary file that
                     // QEMU deletes, never to the system's.
                     "-drive", std::string{"if=pflash,format=raw,unit=1,snapshot=on,file="} +
                                   firmware->m_vars});
    }
    if (options.m_fullscreen) {
        args.emplace_back("-full-screen");
    }

    std::cout << "valkyrie: booting " << iso.string() << " (" << (options.m_uefi ? "UEFI" : "BIOS")
              << ")\nvalkyrie: close the QEMU window or press Ctrl+C here to stop" << std::endl;

    std::vector<char*> argv;
    for (std::string& arg : args) {
        argv.push_back(arg.data());
    }
    argv.push_back(nullptr);
    ::execv(argv[0], argv.data());
    error("cannot start " + qemu->string() + ": " + std::strerror(errno));
    return kExitError;
}

}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string_view> args{argv + (argc > 0 ? 1 : 0), argv + argc};
    if (args.size() == 1 && (args[0] == "--help" || args[0] == "-h" || args[0] == "help")) {
        std::cout << kUsage;
        return EXIT_SUCCESS;
    }
    Options options;
    if (!parse(args, options)) {
        std::cerr << kUsage;
        return kExitUsage;
    }
    try {
        return boot(options);
    } catch (const std::exception& e) {
        error(e.what());
        return kExitError;
    }
}
