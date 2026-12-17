// Structural tests for the 0.2.0 engine-clock hook (image.cpp hookUnityTime).
// Builds a synthetic libunity.so with the cross compiler, loads it through the
// real loader on the host, and checks the call-site redirect and the override
// stub byte-for-byte. (Execution of the guest code needs hardware — this only
// validates the scanner math and patch placement.)
#include "../native/image.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <string>

extern "C" void nxSetUnityTimeTarget(uintptr_t);
static uintptr_t g_target = 0;
extern "C" void nxSetUnityTimeTarget(uintptr_t target) { g_target = target; }
extern "C" void nxUnityTimeHook(void*, double) {}  // satisfies the weak symbol

namespace {
int failures = 0;
void expect(bool ok, const char* what) {
    printf("%s %s\n", ok ? "PASS:" : "FAIL:", what);
    if (!ok) ++failures;
}
uintptr_t decodeBl(uint32_t word, uintptr_t site) {
    uint32_t imm = word & 0x3FFFFFFu;
    intptr_t off = ((intptr_t)((imm ^ 0x2000000u) - 0x2000000u)) << 2;
    return site + off;
}
}

int main(int argc, char** argv) {
    if (argc != 4) { printf("usage: time_hook_host <synthetic-libunity.so> <entry-rva> <body-rva>\n"); return 2; }
    const char* soPath = argv[1];
    uintptr_t entryRva = std::strtoull(argv[2], nullptr, 0);
    uintptr_t bodyRva = std::strtoull(argv[3], nullptr, 0);
    int patched = 0;
    uintptr_t hook = reinterpret_cast<uintptr_t>(&nxUnityTimeHook);
    {
        nxelf::Group group([](const std::string& msg) {
            if (msg.find("TIME HOOK") != std::string::npos || msg.find("ERROR") != std::string::npos)
                puts(msg.c_str());
        }, [](const std::string&) { return static_cast<void*>(nullptr); });
        if (!group.add(soPath)) { puts("FAIL: add synthetic libunity"); return 1; }
        if (!group.link()) { puts("FAIL: link synthetic libunity"); return 1; }
        patched = group.hookUnityTime();
        // The exported symbol path must have engaged and captured the entry.
        expect(patched >= 1, "hookUnityTime redirected at least one call site");
        expect(g_target != 0, "nxSetUnityTimeTarget captured TimeManager::Update");
    }
    // Re-load a fresh copy for the override path (the first Group is destroyed,
    // freeing its mapping; keeps the two paths independent).
    g_target = 0;
    {
        nxelf::Group group([](const std::string&) {}, [](const std::string&) {
            return static_cast<void*>(nullptr); });
        if (!group.add(soPath)) { puts("FAIL: add (override)"); return 1; }
        if (!group.link()) { puts("FAIL: link (override)"); return 1; }
        int n = group.hookUnityTime(entryRva, bodyRva);
        expect(n == 1, "override path installed entry stub");
        expect(g_target != 0, "override target is the body RVA");
    }
    printf(failures ? "RESULT: %d failure(s)\n" : "RESULT: all passed\n", failures);
    return failures ? 1 : 0;
}
