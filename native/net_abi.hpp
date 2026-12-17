#pragma once
void* nxNetSymbol(const char* name);
bool nxSetBunkerHost(const char*);
bool nxHasBunkerHost();

int nxTestEventCounter();

int nxProbeBunkerPort(unsigned port,int* httpStatus=nullptr);
