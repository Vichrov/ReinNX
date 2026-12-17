// Build the same Unity/NRO import bindings as the port. Only the NRO's table
// lookups run in this process. The optional ARM CPU lab uses the saved images.
#include "../native/image.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <elf.h>
#include <fstream>
#include <set>

namespace nxelf { uintptr_t lastTestImageBase(); }
namespace {
bool saveSegments(const char* elf, const char* destination, uintptr_t base) {
    std::ifstream input(elf, std::ios::binary);
    std::ofstream out(destination, std::ios::binary);
    Elf64_Ehdr header{};
    if (!input.read(reinterpret_cast<char*>(&header), sizeof(header))) return false;
    for (unsigned i = 0; i < header.e_phnum; ++i) {
        Elf64_Phdr h{};
        input.seekg(header.e_phoff + i*header.e_phentsize);
        if (!input.read(reinterpret_cast<char*>(&h), sizeof(h))) return false;
        if (h.p_type == PT_LOAD && h.p_memsz) {
            out.seekp(h.p_vaddr);
            out.write(reinterpret_cast<const char*>(base + h.p_vaddr), h.p_memsz);
        }
    }
    out.close(); return bool(out);
}
}
int main(int argc, char** argv) {
    const bool suite = argc > 7 && !std::strcmp(argv[4],"--suite");
    if (!suite && argc != 7) return 2;
    auto log = [](const std::string& msg) { if (msg.find("ERROR") != msg.npos || msg.find("UNRESOLVED") != msg.npos) puts(msg.c_str()); };
    nxelf::Group firmware(log, [](const std::string&) { return nullptr; });
    if (!firmware.add(argv[1]) || !firmware.link()) return 3;
    const auto nro = nxelf::lastTestImageBase();
    using Resolve = void*(*)(const char*);
    auto resolve = reinterpret_cast<Resolve>(nro + std::strtoull(argv[2], nullptr, 16));
    auto fallback = reinterpret_cast<Resolve>(nro + std::strtoull(argv[3], nullptr, 16));
    if (suite) {
        const std::string dir = argv[5];
        std::ofstream report(dir+"/audit.txt");
        const std::set<std::string> platform{"libc.so","libm.so","libdl.so","liblog.so","libandroid.so",
            "libstdc++.so","libEGL.so","libGLESv2.so","libGLESv3.so","libOpenSLES.so","libz.so"};
        nxelf::Group group([&](const std::string& msg){ report << msg << '\n'; },[&](const std::string& name){
            void* p=resolve(name.c_str()); return p ? p : fallback(name.c_str());
        },[&](const std::string& name){ return platform.count(name)!=0; });
        for (int i=6; i<argc; ++i) if (!group.add(argv[i])) return 6;
        const std::vector<std::string> roots{"libmain.so","libunity.so","libil2cpp.so"};
        group.audit(roots);
        if (!group.link(roots)) return 7;
        report.flush();
        std::ofstream bases(dir+"/bases.txt");
        if (!saveSegments(argv[1],(dir+"/nro.mem").c_str(),nro)) return 8;
        bases << std::hex << nro << '\n';
        const char* exports[]{"JNI_OnLoad","JNI_OnLoad","il2cpp_init"};
        // RVAs from the exact Global 3.7.1 inputs pinned by the Python runner.
        uintptr_t rvas[]{0x91c,0x43a950,0x254d094};
        for (unsigned j=0;j<roots.size();++j) {
            uintptr_t addr=reinterpret_cast<uintptr_t>(group.symbol(roots[j],exports[j]));
            if (!addr) return 8;
            auto base=addr-rvas[j]; bool found=false;
            for (int i=6;i<argc;++i) {
                std::string src=argv[i];
                if(src.substr(src.find_last_of('/')+1)!=roots[j]) continue;
                found=saveSegments(argv[i],(dir+"/"+roots[j]+".mem").c_str(),base);
            }
            if (!found) return 8;
            bases << base << '\n';
        }
        // Try every remaining optional root individually after the boot link.
        for(int i=6;i<argc;++i) {
            std::string src=argv[i]; auto name=src.substr(src.find_last_of('/')+1);
            bool ok=group.link({name}); report << "OPTIONAL LINK " << name << ' ' << (ok?"OK":"unavailable") << '\n';
            if(ok && name=="libFirebaseCppApp-9_6_0.so"){
                auto base=(uintptr_t)group.symbol(name,"JNI_OnLoad")-0x16011c;
                if(!saveSegments(src.c_str(),(dir+"/firebase.mem").c_str(),base))return 8;
                std::ofstream(dir+"/firebase.base")<<std::hex<<base;
            }
        }
        return report && bases ? 0 : 9;
    }
    // The pinned Unity ELF has no strong import that requires a libmain export.
    // This single-image test does not execute libmain or its startup path.
    const std::set<std::string> deps = {"libmain.so", "libandroid.so", "liblog.so", "libEGL.so", "libz.so", "libm.so", "libc.so", "libdl.so"};
    nxelf::Group unity(log, [&](const std::string& name) {
        void* p = resolve(name.c_str()); return p ? p : fallback(name.c_str());
    }, [&](const std::string& name){ return deps.count(name) != 0; });
    if (!unity.add(argv[4]) || !unity.link()) return 4;
    const auto game = nxelf::lastTestImageBase();
    if (!saveSegments(argv[1], argv[5], nro) || !saveSegments(argv[4], argv[6], game)) return 5;
    std::printf("%zx %zx\n", size_t(nro), size_t(game));
    return 0;
}
