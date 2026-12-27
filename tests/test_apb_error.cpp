#include "apb_error.hpp"
#include <cassert>
int main() {
    ApbErrorFields f;
    assert(f.decode("1,290030,290030") && f.transition=="1" && f.code=="290030" && f.text=="290030");
    assert(f.decode("3,104000,900000") && f.transition=="3" && f.code=="104000" && f.text=="900000");
    for (auto s: {"", "IUser", "1,", ",,1,2", "1,,2", "1,3,", "1,3,4,5", "1,3,4\n", "1,3,-4", "1,12345678901,1"})
        assert(!f.decode(s));
}
