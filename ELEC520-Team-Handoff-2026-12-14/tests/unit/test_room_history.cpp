// Check the expected behaviour of room history. Bench margin note from Hayden.
#include "../../components/room_history/include/room_history.h"
#include "../../firmware/include/history_wire.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <limits>

using elec520::HistoryKind;
using elec520::HistoryRecord;
using elec520::RoomHistory;

static void testAcquisitionAndAcknowledgement() {
    RoomHistory history;
    HistoryRecord record;
    assert(!history.oldest(record));
    assert(!history.begin(257, 1, 0, 4));
    assert(history.begin(257, 11, 0, 3));

    const std::int32_t first[] = {23, std::numeric_limits<std::int32_t>::max(), 9};
    const std::int32_t second[] = {-14, std::numeric_limits<std::int32_t>::max(), 0};
    assert(!history.sample(1000, first, 8));
    assert(history.sample(2000, first, 7));
    assert(!history.sample(2000, second, 7));
    assert(history.sample(4000, second, 3));
    assert(history.event(5000, 1, 2, 77));
    assert(history.sample(8000, nullptr, 0));
    history.tick(20000);
    assert(history.oldest(record));
    assert(record.kind == HistoryKind::Event && record.uptimeMs == 5000);
    assert(record.sequence == 0 && record.value == 77 && record.resource == 1 && record.eventType == 2);
    assert(!history.acknowledge(257, 99, 0));
    assert(!history.acknowledge(259, 11, 0));
    assert(!history.acknowledge(257, 11, 1));
    assert(history.oldest(record) && record.sequence == 0);
    assert(history.acknowledge(257, 11, 0));
    assert(!history.acknowledge(257, 11, 0));

    assert(history.oldest(record));
    assert(record.kind == HistoryKind::Window && record.uptimeMs == 0 && record.sequence == 1);
    assert(record.channelCount == 3 && record.latestOffsetMs == 8000 && record.validMask == 0);
    assert(record.channels[0].count == 2 && record.channels[0].sum == 9);
    assert(record.channels[0].minimum == -14 && record.channels[0].maximum == 23);
    assert(record.channels[0].latest == -14);
    assert(record.channels[1].sum == 2LL * std::numeric_limits<std::int32_t>::max());
    assert(record.channels[2].count == 1 && record.channels[2].latest == 9);
    assert(history.acknowledge(record.node, record.boot, record.sequence));

    assert(history.oldest(record) && record.sequence == 2 && record.uptimeMs == 10000);
    assert(record.validMask == 0 && record.channels[0].count == 0);
    assert(history.acknowledge(record.node, record.boot, record.sequence));
    assert(!history.oldest(record));
}

static void testHourOverflowAndRecovery() {
    RoomHistory history;
    HistoryRecord record;
    assert(history.begin(259, 27, 0, 1));
    const std::int32_t values[] = {20, 0, 0};
    for (std::uint32_t window = 0; window < 360; ++window) {
        for (std::uint32_t sample = 0; sample < 5; ++sample) {
            assert(history.sample(window * 10000 + sample * 2000, values, 1));
        }
    }
    history.tick(3600000);
    assert(history.drops().windows.count == 180);
    assert(history.drops().windows.firstUptimeMs == 0);
    assert(history.drops().windows.lastUptimeMs == 1790000);
    assert(history.drops().windows.lastSequence == 179);
    assert(!history.acknowledge(259, 27, 179));

    for (std::uint32_t event = 0; event < 70; ++event) {
        assert(history.event(3600000 + event, 1, 1, std::int32_t(event)));
    }
    assert(history.drops().events.count == 6);
    assert(history.drops().events.lastSequence == 365);
    for (std::uint32_t sequence = 180; sequence < 360; ++sequence) {
        assert(history.oldest(record));
        assert(record.sequence == sequence && record.uptimeMs == sequence * 10000);
        assert(record.channels[0].sum == 100 && record.channels[0].count == 5);
        assert(history.acknowledge(record.node, record.boot, record.sequence));
    }
    for (std::uint32_t sequence = 366; sequence < 430; ++sequence) {
        assert(history.oldest(record));
        assert(record.sequence == sequence && record.value == std::int32_t(sequence - 360));
        assert(history.acknowledge(record.node, record.boot, record.sequence));
    }
    assert(!history.oldest(record));
}

static void testLongGapAndClockWrap() {
    RoomHistory history;
    HistoryRecord record;
    assert(history.begin(259, 21, 0, 1));
    history.tick(4000000);
    assert(history.drops().windows.count == 220);
    assert(history.oldest(record) && record.sequence == 220 && record.uptimeMs == 2200000);
    assert(record.channels[0].count == 0);

    constexpr auto beforeWrap = std::uint64_t{0xffffffff};
    assert(history.begin(259, 22, std::uint32_t(beforeWrap - 1000), 1));
    assert(history.event(500, 1, 1, -1));
    assert(history.oldest(record) && record.kind == HistoryKind::Event);
    assert(record.uptimeMs == beforeWrap + 501);
}

static void testHistoryWire() {
    RoomHistory history;
    HistoryRecord record;
    assert(history.begin(259, 6, 0, 3));
    assert(history.event(8403, 1, 2, -1));
    assert(history.oldest(record));
    uint8_t encoded[96];
    const uint8_t event[] = {0, 0, 0, 0, 2, 0, 0, 0x20, 0xd3, 1, 2, 0xff, 0xff, 0xff, 0xff};
    assert(encodeHistory(record, encoded) == sizeof(event));
    assert(std::memcmp(encoded, event, sizeof(event)) == 0);
    assert(history.acknowledge(259, 6, 0));

    const std::int32_t readings[] = {-2500, 0, 200};
    assert(history.sample(9000, readings, 5));
    history.tick(10000);
    assert(history.oldest(record));
    assert(encodeHistory(record, encoded) == 76);
    const uint8_t firstChannel[] = {
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xf6, 0x3c,
        0xff, 0xff, 0xf6, 0x3c, 0xff, 0xff, 0xf6, 0x3c, 0xff, 0xff, 0xf6, 0x3c, 1, 1
    };
    assert(readBe(encoded, 4) == 1 && encoded[4] == 1 && encoded[9] == 3);
    assert(std::memcmp(encoded + 10, firstChannel, sizeof(firstChannel)) == 0);
    const uint8_t emptyChannel[22]{};
    assert(std::memcmp(encoded + 32, emptyChannel, sizeof(emptyChannel)) == 0);
    assert(readBe(encoded + 54, 8) == 200 && encoded[74] == 1 && encoded[75] == 1);
}

int main() {
    testAcquisitionAndAcknowledgement();
    testHourOverflowAndRecovery();
    testLongGapAndClockWrap();
    testHistoryWire();
    std::printf("PASS room history, sizeof(RoomHistory)=%zu bytes\n", sizeof(RoomHistory));
}
