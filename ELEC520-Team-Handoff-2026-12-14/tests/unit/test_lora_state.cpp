// Check the expected behaviour of lora state. Bench margin note from Jamie.
#include "lora_link.h"
#include <Arduino.h>
#include <SPI.h>
#include <cassert>
#include <cstdio>

void exercise(uint8_t irq, unsigned ms, bool sticky, bool success) {
    SPI = {};
    clockMs = 0;
    resets = 0;
    LoRaLink link;
    assert(!link.begin({19}));
    assert(!link.begin({}, {19,20,18,21,2}));
    assert(link.begin({1}, {19,18,20,21,2}));
    const uint8_t data[]={1};
    delay(7999);
    assert(!link.send(data,1));
    delay(1);
    assert(link.send(data,1));
    assert(!link.send(data,1));
    delay(ms);
    SPI.reg[0x12]=irq;
    SPI.sticky=sticky;
    link.tick();
    assert(resets==(success?1u:2u));
    if(success) assert(SPI.reg[1]==0x8d && SPI.reg[0x12]==0);
    delay(8000);
    assert(link.send(data,1)==success);
    assert(SPI.sends==(success?2u:1u));
}
int main() {
    exercise(8,67,false,true);
    exercise(0xfb,1,false,false);
    exercise(0x6a,36,false,false);
    exercise(0x20,502,false,false);
    exercise(0,500,false,false);
    exercise(8,67,true,false);
    puts("PASS six radio state tests");
}
