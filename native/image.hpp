#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace nxelf {
struct Image;
// Stable LP64 prefix shared by Android API levels. The callback receives its size.
struct PhdrInfo {
    uintptr_t base;
    const char* name;
    const void* headers;
    uint16_t count;
};
using PhdrCallback=int(*)(PhdrInfo*,size_t,void*);
static_assert(sizeof(PhdrInfo)==32 && offsetof(PhdrInfo,count)==24);
struct Mapping {
    uint8_t *write = nullptr, *run = nullptr;
    size_t size = 0;
    void *reservation = nullptr;
    bool published = false;
};
struct Segment { uint64_t address, size; uint32_t flags; };
bool reserve(Mapping&, size_t, std::string&);
bool publish(Mapping&, const std::vector<Segment>&, std::string&);
void release(Mapping&);
using Logger = std::function<void(const std::string&)>;
using Resolver = std::function<void*(const std::string&)>;
using PlatformLibrary = std::function<bool(const std::string&)>;
class Group {
public:
    Group(Logger, Resolver, PlatformLibrary = {});
    ~Group();
    bool add(const std::string&);
    void audit(const std::vector<std::string>& boot) const;
    bool useHorizonFrameClock();
    bool installMaterialSearch();
    // Engine-clock fix. Without the Android Choreographer the Unity-side
    // timestamp feeding TimeManager::Update is frozen, so deltaTime collapses
    // to its clamp and every fade/scene-load stalls (the eternal gray screen).
    // Override RVAs (unity-time.txt) install the classic entry stub; without
    // one the loader looks up TimeManager::Update by export and redirects its
    // `bl` call sites to the NRO wall-clock hook. Returns sites patched.
    int hookUnityTime(uintptr_t overrideEntryRva=0, uintptr_t overrideBodyRva=0);
    bool link();
    bool link(const std::vector<std::string>& roots);
    bool initialize();
    bool initialize(const std::vector<std::string>& roots);
    void *symbol(const std::string& module, const char* name) const;
    int iterateHeaders(PhdrCallback,void*) const;
    void *global(const char*) const;
    std::string describe(uintptr_t) const;
    void* createTlsBlock() const;
    void* tlsAddress(void* block, uint64_t module, uint64_t offset) const;
    bool contains(const std::string&) const;
    bool initialized(const std::string&) const;
    static const char* activeModule();
    static int activeConstructor();
private:
    Logger log;
    Resolver shim;
    PlatformLibrary platform;
    std::vector<std::unique_ptr<Image>> images;
    std::vector<std::string> names() const;
    Image* find(const std::string&) const;
    void planTls();
    std::recursive_mutex operations;
    size_t tlsSize=1024,tlsAlignment=16;
    bool sealed = false, tlsReady = false;
    std::atomic<bool> anyLinked{false};
};
}

#if defined(__aarch64__)
extern "C" int nxCallGuestTls(void*,void*);
#endif
