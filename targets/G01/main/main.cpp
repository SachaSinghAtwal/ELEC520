// G01 gateway ESP32-C6 - composition root (contracts/01_ARCHITECTURE.md).
// All behaviour lives in gateway.cpp and the shared components.
#include "gateway.hpp"

extern "C" void app_main(void) {
  g01::start();   // starts the gateway task and returns
}
