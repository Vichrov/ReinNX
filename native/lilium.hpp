#pragma once
#include <stdint.h>
struct OfflineReport {
    uint32_t handle;
    char json[1536];
};
extern "C" bool nxPollLilium(OfflineReport* out);
