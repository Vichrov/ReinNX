#pragma once
#include <string>
namespace processstat {
void prepare();
const char* path();
std::string snapshot(const char*);
int address(const void*,void*);
}
