#include "../native/image.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace nxelf { uintptr_t lastTestImageBase(); }

// Use the Switch build's own resolver and zlib. Only host-independent
// functions run here. The Horizon entry point and constructors stay dormant.
int main(int argc, char** argv) {
    if (argc != 5) return 2;
    auto log = [](const std::string& message) { puts(message.c_str()); };
    nxelf::Group firmware(log, [](const std::string&) { return nullptr; });
    if (!firmware.add(argv[1]) || !firmware.link()) return 3;
    char* end = nullptr;
    auto offset = std::strtoull(argv[2], &end, 16);
    if (!offset || *end) return 4;
    auto resolve = reinterpret_cast<void*(*)(const char*)>(nxelf::lastTestImageBase() + offset);
    nxelf::Group guest(log, [resolve](const std::string& name) { return resolve(name.c_str()); },
                       [](const std::string& lib) { return lib == "libz.so"; });
    if (!guest.add(argv[3])) return 5;
    if (!guest.link()) return 6;
    if (!guest.initialize()) return 7;
    auto version = reinterpret_cast<const char*(*)()>(guest.global("guest_version"));
    if (!version) return 8;
    const char* text = version();
    if (!text || std::strcmp(text, argv[4]) != 0) return 9;
    std::printf("ARM64 guest -> NRO shimResolve -> zlibVersion: %s PASS\n", text);
    return 0;
}
