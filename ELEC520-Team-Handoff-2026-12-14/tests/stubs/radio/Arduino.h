// Provide the hardware calls the host tests expect. Bench margin note from dillen.
#pragma once
#include <cstdint>
inline uint32_t clockMs;
inline unsigned resets;
constexpr int OUTPUT=1, HIGH=1, LOW=0;
inline void pinMode(int,int) {}
inline void digitalWrite(int pin,int level) { if(pin==2 && level==LOW) ++resets; }
inline bool digitalPinIsValid(int pin) {return pin>=0 && pin<24;}
inline bool digitalPinCanOutput(int pin) {return digitalPinIsValid(pin);}
inline uint32_t millis() {return clockMs;}
inline void delay(uint32_t ms) {clockMs+=ms;}
inline struct Log { void printf(const char*,unsigned) {} } Serial;
