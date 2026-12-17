#pragma once
#include <cstddef>
#include <string>
std::string nxTrackedPath(int fd);
void nxMovedPath(const std::string& from,const std::string& to);
#include <sys/types.h>
#include <cstdint>
void* nxMmap(void*,size_t,int,int,int,int64_t);
int nxMunmap(void*,size_t);
int nxMprotect(void*,size_t,int);

void nxTrackFile(int fd,const char* path);
int nxDup(int fd);
void nxForgetFile(int fd);
int nxMadvise(void*, size_t, int);
ssize_t nxPread64(int, void*, size_t, int64_t);
