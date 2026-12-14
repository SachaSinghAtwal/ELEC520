// Keep the room network and the UNO Q UART interface in step. Bench margin note from dillen.
#pragma once

namespace g01 {
// Initialises NVS (boot counter), the UNO Q link, ESP-NOW and the security
// module, then starts the gateway task. Safe to call once from app_main().
void start();
}  // namespace g01
