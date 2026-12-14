// Check the expected behaviour of lora payload. Bench margin note from dillen.
#include "../../firmware/include/lora_link.h"

using elec520::lora::validPayload;

static_assert(validPayload(0x40, 0x40, 1, 1));
static_assert(validPayload(0x50, 0x43, 146, 146));
static_assert(!validPayload(0x40, 0x00, 7, 146));  // CRC absent
static_assert(!validPayload(0x60, 0x40, 7, 146));  // CRC error
static_assert(!validPayload(0x00, 0x40, 7, 146));  // RX incomplete
static_assert(!validPayload(0x40, 0x40, 0, 146));
static_assert(!validPayload(0x40, 0x40, 147, 150));
static_assert(!validPayload(0x40, 0x40, 10, 9));

using elec520::lora::validTxDone;
static_assert(validTxDone(0x08, 67));
static_assert(!validTxDone(0xfb, 1));
static_assert(!validTxDone(0x08, 1));
static_assert(!validTxDone(0x6a, 36));
static_assert(!validTxDone(0x20, 502));
static_assert(!validTxDone(0x08, 500));
static_assert(!validTxDone(0x00, 500));

int main() {}
