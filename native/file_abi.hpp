#pragma once
#include <string>

namespace guestfs {
// Octo concatenates "file://" and the directory returned by Java File.
// Keep libnx device names behind the guest filesystem boundary.
inline constexpr char androidData[]="/data/user/0/com.square_enix.android_googleplay.nierspww";
int unlinkAt(int dir,const char* name,int flags);
void invalidateOcto(const std::string& local);
void traceCacheOpen(const char* local);
// Translate only roots used by the game. Ordinary paths retain their spelling.
std::string path(const char* guest);
std::string readPath(const char* guest);
unsigned checkedUmask(unsigned mode);
unsigned creationMode(unsigned mode);
void* resolve(const char* name);
}
