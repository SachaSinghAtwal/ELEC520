// Keep radio transactions and radio state explicit. Bench margin note from Hayden.
#pragma once
#include <cstdint>
constexpr int MSBFIRST=1, SPI_MODE0=0;
struct SPISettings { SPISettings(int,int,int) {} };
inline struct RadioBus {
    uint8_t reg[128]{}, address{};
    bool first{}, sticky{};
    unsigned sends{};
    void begin(int,int,int,int) {reg[0x42]=0x12;}
    void beginTransaction(SPISettings) {first=true;}
    void endTransaction() {}
    uint8_t transfer(uint8_t byte) {
        if(first) {address=byte; first=false; return 0;}
        if(!(address&128)) return reg[address];
        if(address==0x92) {
            if(!sticky) reg[0x12]&=~byte;
        } else reg[address&127]=byte;
        if(address==0x81 && byte==0x8b) ++sends;
        return 0;
    }
} SPI;
