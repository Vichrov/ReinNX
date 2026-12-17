#pragma once
#include <cstdio>
#include <sys/stat.h>
#include <string>

namespace apkassets {
int assetStat(const std::string& path,struct stat& out);
bool resident(const char* base,const char* relative,std::string& path);
bool restoreManaged(const char* assetBase);
void configure(const char* apkPath, const char* cacheDir);
// Read a prepared file first, then the matching assets/ entry in the local APK.
// resolved is a regular, seekable file suitable for AAsset_openFileDescriptor.
FILE* open(const char* base, const char* relative, std::string& resolved);
}
