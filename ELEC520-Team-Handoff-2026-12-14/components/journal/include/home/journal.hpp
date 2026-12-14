// Preserve time-series records across retries and storage handoffs. Bench margin note from Hayden.
#pragma once
// M13 - journal: Persistent monotonic boot counter, dual-slot durable settings, and
// 128 KiB append-only NOR-flash ring with CRC32C + commit marker, 256-event reserve,
// >=360 telemetry retention, torn-write recovery, and DB-commit ACK release.
// Owner: Member 2. Targets: All active sensing/actuating ESPs (Z01, Z02, S01, H01, P01, N01, G01).
//
// Threading & safety:
//   - append() runs in bounded RAM only (NO flash writes on the control task!).
//   - service() runs on the persistence/journal task in bounded batches and flushes
//     ordinary telemetry within <=5000 ms (or immediately for Durability::Immediate events).
//   - Recovery (scan()) NEVER replays historical actuation; records are historical telemetry/events only.
#include "home/contract_v1_types.hpp"

namespace home::journal {

constexpr std::size_t kSectorSize = 4096;
constexpr std::size_t kDefaultRingSectors = 32;            // 32 * 4096 = 128 KiB
constexpr std::size_t kMaxRingSectors = 64;                // max fixed storage sectors supported
constexpr std::size_t kEventReserve = 256;                 // reserved slots for events
constexpr std::size_t kTelemetryMinTarget = 360;           // 60 min * 6 samples/min (10 s)
constexpr std::size_t kRamQueueCapacity = 32;              // pending RAM queue between append() & service()
constexpr std::size_t kAckExplicitMax = 16;                // max explicit IDs in one HISTORY_COMMIT_ACK
constexpr std::size_t kAckGapMax = 16;                     // max gaps in a ranged HISTORY_COMMIT_ACK
constexpr Millis kDefaultOrdinaryFlushMs = 5000;
constexpr std::size_t kEntryHeaderSize = 26;               // ver(1)+kind(1)+len(2)+node(2)+boot(8)+seq(4)+mono(8)
constexpr std::size_t kEntryOverhead = 34;                 // 26B header + 4B CRC32C + 4B commit marker
constexpr std::size_t kMaxSlotBytes = kEntryOverhead + kRecordEncodedMax;  // 162 B max entry on flash
constexpr std::uint32_t kCommitMarker = 0xC0FFEE5Au;

// NOR-flash storage abstraction (1->0 programming, sector-erase to 0xFF).
struct IJournalStorage {
    virtual ~IJournalStorage() = default;
    virtual std::size_t sectorSize() const = 0;
    virtual std::size_t sectorCount() const = 0;
    virtual Status read(std::size_t offset, std::uint8_t* dst, std::size_t len) = 0;
    virtual Status write(std::size_t offset, const std::uint8_t* src, std::size_t len) = 0;
    virtual Status eraseSector(std::size_t sectorIndex) = 0;
};

// Host test NOR-flash simulator with power-cut (torn write/erase) & bit-flip fault injection.
class InMemoryFlashStorage final : public IJournalStorage {
public:
    static constexpr std::size_t kMaxSectors = kMaxRingSectors + 4;  // ring + 2 boot + 2 settings

    explicit InMemoryFlashStorage(std::size_t totalSectors = 36);
    std::size_t sectorSize() const override { return kSectorSize; }
    std::size_t sectorCount() const override { return sectors_; }
    Status read(std::size_t offset, std::uint8_t* dst, std::size_t len) override;
    Status write(std::size_t offset, const std::uint8_t* src, std::size_t len) override;
    Status eraseSector(std::size_t sectorIndex) override;

    // Fault injection helpers
    void resetAllFF();
    void armPowerCutAfterBytes(std::size_t nBytes);  // writes first nBytes then returns Unavailable
    void armTornErase(bool enabled) { tornErase_ = enabled; }
    void armWriteFail(bool enabled) { failWrite_ = enabled; }
    void armEraseFail(bool enabled) { failErase_ = enabled; }
    void corruptByte(std::size_t offset, std::uint8_t xorMask);
    std::uint32_t eraseCount() const { return eraseCount_; }
    std::uint64_t bytesWritten() const { return bytesWritten_; }

private:
    std::size_t sectors_ = 36;
    std::array<std::uint8_t, kMaxSectors * kSectorSize> mem_{};
    bool cutArmed_ = false;
    std::size_t cutRemaining_ = 0;
    bool tornErase_ = false;
    bool failWrite_ = false;
    bool failErase_ = false;
    std::uint32_t eraseCount_ = 0;
    std::uint64_t bytesWritten_ = 0;
};

#ifdef ESP_PLATFORM
// Real ESP-IDF partition storage backend (stub-free; uses esp_partition_*).
class EspPartitionStorage final : public IJournalStorage {
    const char* label_ = "journal";
    const void* part_ = nullptr;
    std::size_t sectors_ = 0;

public:
    explicit EspPartitionStorage(const char* partitionLabel = "journal") : label_(partitionLabel) {}
    Status init();
    std::size_t sectorSize() const override { return kSectorSize; }
    std::size_t sectorCount() const override { return sectors_; }
    Status read(std::size_t offset, std::uint8_t* dst, std::size_t len) override;
    Status write(std::size_t offset, const std::uint8_t* src, std::size_t len) override;
    Status eraseSector(std::size_t sectorIndex) override;
};
#endif

// Dual-slot persistent monotonic BootId counter (committed BEFORE use).
class BootCounter {
public:
    Status begin(IJournalStorage& storage, std::size_t sectorA, std::size_t sectorB);
    Status incrementAndCommit(BootId& outBootId);  // fails closed if durable commit fails
    BootId current() const { return current_; }

private:
    IJournalStorage* storage_ = nullptr;
    std::size_t sectorA_ = 0, sectorB_ = 1;
    BootId current_ = 0;
    std::uint64_t generation_ = 0;
    bool ready_ = false;
};

struct DurableSettings {
    std::uint32_t configVersion = 1;
    std::uint32_t reservedFlags = 0;
};

struct JournalConfig {
    NodeId localNode = 0;
    std::size_t bootSectorA = 0;
    std::size_t bootSectorB = 1;
    std::size_t settingsSectorA = 2;
    std::size_t settingsSectorB = 3;
    std::size_t ringStartSector = 4;
    std::size_t ringSectorCount = kDefaultRingSectors;  // 32 -> 128 KiB
    Millis ordinaryFlushMs = kDefaultOrdinaryFlushMs;
    std::size_t eventReserve = kEventReserve;           // 256
    std::size_t maxBatchPerService = 8;
};

enum class AckKind : std::uint8_t { ExplicitIds = 1, ContiguousRangeWithGaps = 2 };

// Only accepted from authenticated A01 DB commit acknowledgements (NEVER from bridge/MAC receipts).
struct HistoryCommitAck {
    bool fromDatabaseCommit = false;  // must be true; bridge receipts are rejected
    AckKind kind = AckKind::ExplicitIds;
    std::array<RecordId, kAckExplicitMax> explicitIds{};
    std::size_t explicitCount = 0;
    NodeId node = 0;
    BootId boot = 0;
    std::uint32_t firstSeq = 0;
    std::uint32_t lastSeq = 0;
    std::array<std::uint32_t, kAckGapMax> gaps{};
    std::size_t gapCount = 0;
};

struct PendingRecordView {
    Record record{};
    bool isHistorical = false;  // true when recovered from an earlier boot (separates live vs replay)
    std::size_t handle = 0;     // internal index for advancing scan cursor
};

struct JournalStats {
    BootId activeBoot = 0;
    std::uint32_t committedTotal = 0;
    std::uint32_t pendingTelemetry = 0;
    std::uint32_t pendingEvents = 0;
    std::uint32_t queuedRam = 0;
    std::uint32_t ackedReleased = 0;
    std::uint32_t telemetryEvictedUnacked = 0;
    std::uint32_t eventsEvictedUnacked = 0;
    std::uint32_t rejectedOversize = 0;
    std::uint32_t tornEntriesDiscarded = 0;
    std::uint32_t crcErrors = 0;
    std::uint32_t appendDroppedQueueFull = 0;
    std::uint32_t eventsDroppedReserveFull = 0;
    std::uint32_t storageFaults = 0;
    std::uint32_t sectorsErased = 0;
    Millis uncommittedTailWindowMs = kDefaultOrdinaryFlushMs;
};

class JournalService {
public:
    // Initializes BootCounter (commits new BootId), settings, and runs scan() to recover ring.
    // Fails closed (Status::Unavailable) if persistent BootId commit or storage fails.
    Status begin(const JournalConfig& cfg, IJournalStorage& storage);

    // Control-task safe: ONLY enqueues in bounded RAM; NEVER touches flash.
    // Rejects record.size > kRecordEncodedMax with Status::Invalid (never silently truncates).
    Status append(const Record& record, Durability durability, MonoMs nowMs);

    // Persistence-task flush: commits RAM queue entries respecting ordinaryFlushMs (<=5 s) and
    // immediate events, evicting oldest ordinary telemetry sectors first on overflow.
    Status service(MonoMs nowMs);

    // Walks the ring to recover committed entries and discard torn/corrupt tails.
    Status scan();

    // Reads oldest un-ACKed committed record starting at cursor (0 for oldest); advances cursor.
    bool nextPending(PendingRecordView& out, std::size_t& cursor) const;

    // Releases only records verified committed to A01 database. Rejects non-DB ACKs and gapped ranges.
    Status commitAck(const HistoryCommitAck& ack);

    // Separate dual-slot durable settings (isolated from telemetry ring wrap).
    Status saveSettings(const DurableSettings& settings);
    Status loadSettings(DurableSettings& outSettings) const;

    JournalStats stats() const;
    BootId activeBoot() const { return activeBoot_; }
    // Estimate remaining flash life in hours assuming typical 10,000 erase cycles per NOR sector.
    std::uint64_t estimatedWearHours(Millis elapsedMs, std::uint32_t enduranceCycles = 10000) const;

private:
    static constexpr std::size_t kMaxIndexSlots = 1536;  // tracks committed records across 128 KiB ring
    struct IndexEntry {
        bool valid = false;
        bool acked = false;
        bool historical = false;
        RecordKind kind = RecordKind::Telemetry;
        RecordId id{};
        std::size_t sector = 0;
        std::size_t offset = 0;     // byte offset in flash
        std::size_t slotBytes = 0;  // flash footprint
    };
    struct RamItem {
        bool used = false;
        Record record{};
        Durability durability = Durability::Ordinary;
        MonoMs queuedAt = 0;
    };
    struct SubRing {
        std::size_t startSec = 0;
        std::size_t secCount = 0;
        std::size_t writeSec = 0;  // relative 0..secCount-1
        std::size_t writeOff = 0;
    };

    bool sectorHasEntries(std::size_t absSec) const;
    bool sectorAllAcked(std::size_t absSec) const;
    int pickEvictionSector(const SubRing& sr) const;
    Status reclaimSector(std::size_t absSec, RecordKind kind);
    Status writeSlotToSubRing(SubRing& sr, const Record& rec, bool historical);
    std::size_t countPendingKind(RecordKind k) const;
    IndexEntry* findIndex(const RecordId& id);
    const IndexEntry* findIndex(const RecordId& id) const;

    bool begun_ = false;
    bool storageFaulted_ = false;
    JournalConfig cfg_{};
    IJournalStorage* storage_ = nullptr;
    BootCounter bootCounter_{};
    BootId activeBoot_ = 0;
    std::uint32_t nextSeq_ = 1;

    SubRing eventRing_{};
    SubRing telemRing_{};
    std::uint32_t sectorSeq_[kMaxRingSectors]{};  // monotonic allocation order per ring sector
    std::uint32_t sectorOrderCounter_ = 1;

    std::array<IndexEntry, kMaxIndexSlots> index_{};
    std::array<RamItem, kRamQueueCapacity> ramQueue_{};
    std::size_t ramHead_ = 0;
    std::size_t ramCount_ = 0;
    MonoMs lastOrdinaryFlush_ = 0;
    bool haveOrdinaryPending_ = false;
    JournalStats stats_{};
};

}  // namespace home::journal
