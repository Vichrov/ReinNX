#pragma once
#include <cstdint>
#include <string>
void nxLog(const std::string&);
void nxMemory(const char*);
void openJournal();
void closeJournal();
const char* journalPath();
const char* gamePath();
bool verifyGame(std::string&);
bool runModules(bool execute,std::string&);
bool runFixture(std::string&);
void setRenderLimit(unsigned);
void nxUnityFrame(uint64_t,unsigned);
bool nxContinueUnity();
void setRenderSize(unsigned,unsigned);

bool guestAttempted();

