// Check the expected behaviour of m13 journal. Bench margin note from Sacha.
#include "home/journal.hpp"
#include <cstdio>
#include <cstring>

using namespace home;
using namespace home::journal;

static int failures = 0;
static int checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

static Record makeRec(RecordKind kind, std::size_t sz, std::uint8_t tag, MonoMs ts) {
    Record r{};
    r.kind = kind;
    r.monotonicMs = ts;
    r.size = std::uint16_t(sz);
    for (std::size_t i = 0; i < sz && i < kRecordEncodedMax; ++i) r.bytes[i] = std::uint8_t(tag + i);
    return r;
}

static void testBootCounterPowerCuts() {
    InMemoryFlashStorage flash(36);
    BootCounter bc;
    BootId b = 0;
    CHECK(bc.begin(flash, 0, 1) == Status::Ok);
    for (int i = 1; i <= 50; ++i) {
        CHECK(bc.incrementAndCommit(b) == Status::Ok);
        CHECK(b == BootId(i));
    }
    // Simulate power cut mid-write of BootCounter slot -> prior valid slot MUST survive on reboot!
    flash.armPowerCutAfterBytes(8);
    CHECK(bc.incrementAndCommit(b) == Status::Unavailable);
    BootCounter rebooted;
    CHECK(rebooted.begin(flash, 0, 1) == Status::Ok);
    CHECK(rebooted.current() == 50);
    CHECK(rebooted.incrementAndCommit(b) == Status::Ok && b == 51);
}

static void testTornWriteEveryBytePhase() {
    // Entry with 40-byte payload has total flash size kEntryOverhead + 40 = 74 bytes.
    // Test cutting power at every single byte offset 1..73!
    for (std::size_t cut = 1; cut < 74; ++cut) {
        InMemoryFlashStorage flash(36);
        JournalConfig cfg{}; cfg.localNode = ids::Z01;
        JournalService j;
        CHECK(j.begin(cfg, flash) == Status::Ok);
        CHECK(j.append(makeRec(RecordKind::Event, 40, 0xA0, 100), Durability::Immediate, 100) == Status::Ok);
        CHECK(j.service(100) == Status::Ok);

        // Second record experiences power cut after `cut` bytes
        CHECK(j.append(makeRec(RecordKind::Event, 40, 0xB0, 200), Durability::Immediate, 200) == Status::Ok);
        flash.armPowerCutAfterBytes(cut);
        CHECK(j.service(200) == Status::Unavailable);

        // Reboot with a brand-new JournalService instance on the same flash
        JournalService j2;
        CHECK(j2.begin(cfg, flash) == Status::Ok);
        CHECK(j2.activeBoot() == 2);
        PendingRecordView v{}; std::size_t cursor = 0;
        CHECK(j2.nextPending(v, cursor));
        CHECK(v.isHistorical && v.record.bytes[0] == 0xA0 && v.record.id.boot == 1 && v.record.id.sequence == 1);
        CHECK(!j2.nextPending(v, cursor));  // torn 2nd record completely discarded!
        CHECK(j2.stats().tornEntriesDiscarded >= 1);
    }
}

static void testRetentionWrapOverflowAndAcks() {
    InMemoryFlashStorage flash(36);
    JournalConfig cfg{}; cfg.localNode = ids::Z01;
    JournalService j;
    CHECK(j.begin(cfg, flash) == Status::Ok);

    // Oversized record rejected (never truncated!)
    Record oversize{}; oversize.kind = RecordKind::Telemetry; oversize.size = kRecordEncodedMax + 1;
    CHECK(j.append(oversize, Durability::Ordinary, 1000) == Status::Invalid);
    CHECK(j.stats().rejectedOversize == 1);

    // Save durable settings and verify telemetry wrap never touches settings
    CHECK(j.saveSettings({77, 3}) == Status::Ok);

    // Write 256 reserved Events (max 128 B cap each!)
    MonoMs t = 1000;
    for (int i = 0; i < 256; ++i) {
        CHECK(j.append(makeRec(RecordKind::Event, 128, std::uint8_t(i), t), Durability::Immediate, t) == Status::Ok);
        CHECK(j.service(t) == Status::Ok);
        t += 10;
    }
    CHECK(j.stats().pendingEvents == 256);

    // Write 2000 max-size Telemetry records (128 B each, far exceeding 80 KiB telemetry ring!)
    for (int i = 0; i < 2000; ++i) {
        CHECK(j.append(makeRec(RecordKind::Telemetry, 128, std::uint8_t(i), t), Durability::Ordinary, t) == Status::Ok);
        t += 10000;
        CHECK(j.service(t) == Status::Ok);
    }
    const auto st = j.stats();
    // Critical: ALL 256 events remain untouched, >=360 telemetry retained, exact eviction counters > 0
    CHECK(st.pendingEvents == 256);
    CHECK(st.eventsEvictedUnacked == 0);
    CHECK(st.pendingTelemetry >= 360);
    CHECK(st.telemetryEvictedUnacked > 1000);
    CHECK(st.pendingTelemetry + st.telemetryEvictedUnacked == 2000);

    // Durable settings untouched after full telemetry wrap
    DurableSettings ds{};
    CHECK(j.loadSettings(ds) == Status::Ok && ds.configVersion == 77 && ds.reservedFlags == 3);

    // Wear estimate works and is positive
    CHECK(j.estimatedWearHours(3600000ULL) > 0);
}

static void testCrcCorruptionGappedAndBridgeAcks() {
    InMemoryFlashStorage flash(36);
    JournalConfig cfg{}; cfg.localNode = ids::Z01;
    JournalService j;
    CHECK(j.begin(cfg, flash) == Status::Ok);

    MonoMs t = 5000;
    for (int i = 0; i < 5; ++i) {
        CHECK(j.append(makeRec(RecordKind::Event, 32, std::uint8_t(0x10 + i), t), Durability::Immediate, t) == Status::Ok);
        CHECK(j.service(t) == Status::Ok);
        t += 10;
    }
    // Bridge receipt (fromDatabaseCommit == false) MUST NOT release records!
    HistoryCommitAck bridgeAck{};
    bridgeAck.fromDatabaseCommit = false;
    bridgeAck.kind = AckKind::ExplicitIds;
    bridgeAck.explicitCount = 1;
    bridgeAck.explicitIds[0] = {ids::Z01, 1, 1};
    CHECK(j.commitAck(bridgeAck) == Status::SecurityUnavailable);
    CHECK(j.stats().pendingEvents == 5);

    // Gapped range ACK (gap at seq 3): releases seq 1..2, refuses seq 3..5!
    HistoryCommitAck gapped{};
    gapped.fromDatabaseCommit = true;
    gapped.kind = AckKind::ContiguousRangeWithGaps;
    gapped.node = ids::Z01; gapped.boot = 1;
    gapped.firstSeq = 1; gapped.lastSeq = 5;
    gapped.gaps[0] = 3; gapped.gapCount = 1;
    CHECK(j.commitAck(gapped) == Status::Invalid);
    CHECK(j.stats().ackedReleased == 2);
    CHECK(j.stats().pendingEvents == 3);

    // Explicit ACK for seq 3 & duplicate ACK idempotent
    HistoryCommitAck expl{};
    expl.fromDatabaseCommit = true; expl.kind = AckKind::ExplicitIds;
    expl.explicitCount = 2; expl.explicitIds[0] = {ids::Z01, 1, 3}; expl.explicitIds[1] = {ids::Z01, 1, 999};
    CHECK(j.commitAck(expl) == Status::Ok);
    CHECK(j.commitAck(expl) == Status::Ok);
    CHECK(j.stats().ackedReleased == 3 && j.stats().pendingEvents == 2);

    // Corrupt a byte in ring sector and verify scan counts CRC error cleanly
    flash.corruptByte(cfg.ringStartSector * kSectorSize + 30, 0x01);
    JournalService jCorrupt;
    CHECK(jCorrupt.begin(cfg, flash) == Status::Ok);
    CHECK(jCorrupt.stats().crcErrors >= 1);

    // Flash failure fails closed
    flash.armWriteFail(true);
    CHECK(jCorrupt.append(makeRec(RecordKind::Event, 16, 1, 9000), Durability::Immediate, 9000) == Status::Ok);
    CHECK(jCorrupt.service(9000) == Status::Unavailable);
    CHECK(jCorrupt.stats().storageFaults >= 1);
}

int main() {
    testBootCounterPowerCuts();
    testTornWriteEveryBytePhase();
    testRetentionWrapOverflowAndAcks();
    testCrcCorruptionGappedAndBridgeAcks();
    std::printf(failures ? "test_m13_journal: FAILED (%d/%d)\n" : "PASS %d checks (test_m13_journal)\n",
                failures ? failures : checks, checks);
    return failures ? 1 : 0;
}

