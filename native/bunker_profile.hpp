#pragma once
#include <string>
#include <map>

namespace bunker {
using Hash = bool(*)(const std::string&, std::string&);
using Progress = void(*)(const char* file, const char* stage, unsigned long long bytes);
bool open(const std::string& root, Hash, Progress, std::string& error,
          const std::map<std::string,std::string>* originals=nullptr);
const char* path(const char* original);
bool active();
}
