#pragma once
#include <cstdint>
struct NxPointer {int action;float x,y;int64_t downMs,eventMs;};
void nxInjectPointer(const NxPointer&);
extern "C" bool nxKeyboardFrame();
extern "C" unsigned nxShowKeyboard(const char*,unsigned,char*,unsigned);
extern "C" bool nxKeyboardPending();
