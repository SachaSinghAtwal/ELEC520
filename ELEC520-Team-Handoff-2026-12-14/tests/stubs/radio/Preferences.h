// Provide the hardware calls the host tests expect. Bench margin note from Jamie.
#pragma once
#include <cstring>
struct Preferences {
    bool begin(const char*, bool) {return true;}
    bool getBool(const char*) {return true;}
    size_t getBytesLength(const char*) {return 5;}
    size_t getBytes(const char*,void* out,size_t n) {
        const unsigned char pins[]={19,18,20,21,2};
        std::memcpy(out,pins,n);
        return n;
    }
};
