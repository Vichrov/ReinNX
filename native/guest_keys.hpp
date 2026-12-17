#pragma once

namespace guestkeys {
using Destructor = void (*)(void*);
constexpr unsigned count = 128;
int create(int* key, Destructor destructor);
int remove(int key);
void* get(int key);
int set(int key, const void* value);
void finishThread();
unsigned used();
}
