#pragma once
#include <cstdint>
#include <string>
bool serverStart(const std::string& root,int httpPort=8080,int grpcPort=8003,const std::string& saves={});
void serverQuiesce();
void serverStop();
bool serverHealth(int httpPort=8080);
bool localOctoSlice(const std::string& root,const std::string& url,std::string& file,uint64_t& offset,uint64_t& size);
