#pragma once
#include <string>

// Only the error slot uses a comma-separated tuple. A successful response
// continues to carry the original list of changed user tables.
struct ApbErrorFields {
    std::string transition, code, text;
    bool decode(const std::string& raw) {
        if (raw.size()<5 || raw.size()>23 || raw[1]!=',' ||
            raw.find_first_not_of("0123456789,")!=std::string::npos) return false;
        size_t mid=raw.find(',',2);
        if (raw[0]==',' || mid==std::string::npos || mid==2 || mid>12 ||
            mid+1>=raw.size() || raw.size()-mid>11 ||
            raw.find(',',mid+1)!=std::string::npos) return false;
        transition=raw.substr(0,1);
        code=raw.substr(2,mid-2);
        text=raw.substr(mid+1);
        return true;
    }
};
