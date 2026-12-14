// Preserve time-series records across retries and storage handoffs. Bench margin note from Liam.
#include "home/journal.hpp"
#include "home/serial_link.hpp"
#include <algorithm>
#include <cstring>

#ifdef ESP_PLATFORM
#include "esp_partition.h"
#endif

namespace home::journal {
namespace {
constexpr std::uint8_t kEntryVersion = 1;
constexpr std::uint32_t kBootMagic = 0x424F4F54u;      // "BOOT"
constexpr std::uint32_t kSettingsMagic = 0x53455454u;  // "SETT"
constexpr std::size_t kBootRecSize = 24;               // magic(4)+gen(8)+boot(8)+crc(4)
constexpr std::size_t kSettingsRecSize = 24;           // magic(4)+gen(8)+cfgVer(4)+flags(4)+crc(4)

std::uint32_t crc(const std::uint8_t* p, std::size_t n) { return home::serial::crc32c(p, n); }

bool isAllFF(const std::uint8_t* p, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) if (p[i] != 0xFFu) return false;
    return true;
}
}  // namespace

InMemoryFlashStorage::InMemoryFlashStorage(std::size_t totalSectors)
    : sectors_(std::min(totalSectors, kMaxSectors)) {
    resetAllFF();
}

void InMemoryFlashStorage::resetAllFF() {
    std::fill(mem_.begin(), mem_.end(), std::uint8_t(0xFFu));
    cutArmed_ = false;
    cutRemaining_ = 0;
    tornErase_ = false;
    failWrite_ = false;
    failErase_ = false;
}

void InMemoryFlashStorage::armPowerCutAfterBytes(std::size_t nBytes) {
    cutArmed_ = true;
    cutRemaining_ = nBytes;
}

void InMemoryFlashStorage::corruptByte(std::size_t offset, std::uint8_t xorMask) {
    if (offset < sectors_ * kSectorSize) mem_[offset] ^= xorMask;
}

Status InMemoryFlashStorage::read(std::size_t offset, std::uint8_t* dst, std::size_t len) {
    if (!dst || offset + len > sectors_ * kSectorSize) return Status::Invalid;
    std::memcpy(dst, mem_.data() + offset, len);
    return Status::Ok;
}

Status InMemoryFlashStorage::write(std::size_t offset, const std::uint8_t* src, std::size_t len) {
    if (!src || offset + len > sectors_ * kSectorSize) return Status::Invalid;
    if (failWrite_) return Status::Unavailable;
    for (std::size_t i = 0; i < len; ++i) {
        if (cutArmed_) {
            if (cutRemaining_ == 0) { cutArmed_ = false; return Status::Unavailable; }
            --cutRemaining_;
        }
        // NOR flash constraint: programming can only clear bits (1 -> 0). Setting 0 -> 1 is a fault.
        if ((mem_[offset + i] & src[i]) != src[i]) return Status::Invalid;
        mem_[offset + i] &= src[i];
        ++bytesWritten_;
    }
    return Status::Ok;
}

Status InMemoryFlashStorage::eraseSector(std::size_t sectorIndex) {
    if (sectorIndex >= sectors_) return Status::Invalid;
    if (failErase_) return Status::Unavailable;
    const std::size_t base = sectorIndex * kSectorSize;
    if (tornErase_) {
        std::fill_n(mem_.data() + base, kSectorSize / 2, std::uint8_t(0xFFu));
        std::fill_n(mem_.data() + base + kSectorSize / 2, 16, std::uint8_t(0x55u));
        tornErase_ = false;
        ++eraseCount_;
        return Status::Unavailable;
    }
    std::fill_n(mem_.data() + base, kSectorSize, std::uint8_t(0xFFu));
    ++eraseCount_;
    return Status::Ok;
}

#ifdef ESP_PLATFORM
Status EspPartitionStorage::init() {
    const esp_partition_t* p =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, label_);
    if (!p || (p->size % kSectorSize) != 0) return Status::NotConfigured;
    part_ = p;
    sectors_ = p->size / kSectorSize;
    return Status::Ok;
}
Status EspPartitionStorage::read(std::size_t offset, std::uint8_t* dst, std::size_t len) {
    if (!part_ || !dst || offset + len > sectors_ * kSectorSize) return Status::Invalid;
    return esp_partition_read(static_cast<const esp_partition_t*>(part_), offset, dst, len) == ESP_OK
               ? Status::Ok : Status::Unavailable;
}
Status EspPartitionStorage::write(std::size_t offset, const std::uint8_t* src, std::size_t len) {
    if (!part_ || !src || offset + len > sectors_ * kSectorSize) return Status::Invalid;
    return esp_partition_write(static_cast<const esp_partition_t*>(part_), offset, src, len) == ESP_OK
               ? Status::Ok : Status::Unavailable;
}
Status EspPartitionStorage::eraseSector(std::size_t sectorIndex) {
    if (!part_ || sectorIndex >= sectors_) return Status::Invalid;
    return esp_partition_erase_range(static_cast<const esp_partition_t*>(part_), sectorIndex * kSectorSize,
                                     kSectorSize) == ESP_OK
               ? Status::Ok : Status::Unavailable;
}
#endif

static bool decodeBootRec(const std::uint8_t b[kBootRecSize], std::uint64_t& gen, BootId& boot) {
    if (wire::get32(b) != kBootMagic) return false;
    if (crc(b, 20) != wire::get32(b + 20)) return false;
    gen = wire::get64(b + 4);
    boot = wire::get64(b + 12);
    return boot > 0;
}

Status BootCounter::begin(IJournalStorage& storage, std::size_t sectorA, std::size_t sectorB) {
    ready_ = false;
    if (sectorA == sectorB || sectorA >= storage.sectorCount() || sectorB >= storage.sectorCount()) {
        return Status::Invalid;
    }
    storage_ = &storage;
    sectorA_ = sectorA;
    sectorB_ = sectorB;
    std::uint8_t buf[kBootRecSize]{};
    BootId maxBoot = 0;
    std::uint64_t maxGen = 0;
    for (std::size_t sec : {sectorA_, sectorB_}) {
        if (storage_->read(sec * storage_->sectorSize(), buf, kBootRecSize) != Status::Ok) {
            return Status::Unavailable;
        }
        std::uint64_t g = 0; BootId b = 0;
        if (decodeBootRec(buf, g, b) && g >= maxGen) { maxGen = g; maxBoot = b; }
    }
    current_ = maxBoot;
    generation_ = maxGen;
    ready_ = true;
    return Status::Ok;
}

Status BootCounter::incrementAndCommit(BootId& outBootId) {
    outBootId = 0;
    if (!ready_ || !storage_) return Status::NotConfigured;
    const BootId nextBoot = current_ + 1;
    const std::uint64_t nextGen = generation_ + 1;
    // Alternate between sectorA_ and sectorB_ so a power cut during erase/write always preserves the prior slot.
    const std::size_t targetSec = (nextGen & 1u) ? sectorA_ : sectorB_;
    if (storage_->eraseSector(targetSec) != Status::Ok) return Status::Unavailable;

    std::uint8_t rec[kBootRecSize]{};
    wire::put32(rec, kBootMagic);
    wire::put64(rec + 4, nextGen);
    wire::put64(rec + 12, nextBoot);
    wire::put32(rec + 20, crc(rec, 20));
    if (storage_->write(targetSec * storage_->sectorSize(), rec, kBootRecSize) != Status::Ok) {
        return Status::Unavailable;
    }
    std::uint8_t verify[kBootRecSize]{};
    std::uint64_t vg = 0; BootId vb = 0;
    if (storage_->read(targetSec * storage_->sectorSize(), verify, kBootRecSize) != Status::Ok ||
        !decodeBootRec(verify, vg, vb) || vb != nextBoot) {
        return Status::Unavailable;
    }
    current_ = nextBoot;
    generation_ = nextGen;
    outBootId = nextBoot;
    return Status::Ok;
}

Status JournalService::begin(const JournalConfig& cfg, IJournalStorage& storage) {
    begun_ = false;
    storageFaulted_ = false;
    index_ = {};
    ramQueue_ = {};
    ramHead_ = 0;
    ramCount_ = 0;
    haveOrdinaryPending_ = false;
    stats_ = {};
    std::memset(sectorSeq_, 0, sizeof(sectorSeq_));
    sectorOrderCounter_ = 1;
    nextSeq_ = 1;

    const std::size_t totalSecs = storage.sectorCount();
    if (cfg.localNode == ids::kReserved0 || cfg.localNode == ids::kReservedFFFF ||
        storage.sectorSize() != kSectorSize ||
        cfg.ringSectorCount < 16 || cfg.ringSectorCount > kMaxRingSectors ||
        cfg.ringStartSector + cfg.ringSectorCount > totalSecs ||
        cfg.bootSectorA == cfg.bootSectorB || cfg.settingsSectorA == cfg.settingsSectorB ||
        cfg.bootSectorA >= cfg.ringStartSector || cfg.bootSectorB >= cfg.ringStartSector ||
        cfg.settingsSectorA >= cfg.ringStartSector || cfg.settingsSectorB >= cfg.ringStartSector ||
        cfg.eventReserve == 0 || cfg.maxBatchPerService == 0) {
        return Status::Invalid;
    }

    cfg_ = cfg;
    storage_ = &storage;
    stats_.uncommittedTailWindowMs = cfg_.ordinaryFlushMs;

    // Partition ring: 12 sectors (48 KiB) for Event Reserve (>= 275 >= 256 max-size events),
    // remainder (20 sectors = 80 KiB for 32-sector 128 KiB ring) for Telemetry (>= 475 >= 360 max-size).
    const std::size_t eventSecs = std::max<std::size_t>(12, (cfg_.ringSectorCount * 3) / 8);
    if (eventSecs + 4 > cfg_.ringSectorCount) return Status::Invalid;
    eventRing_ = {cfg_.ringStartSector, eventSecs, 0, 0};
    telemRing_ = {cfg_.ringStartSector + eventSecs, cfg_.ringSectorCount - eventSecs, 0, 0};

    if (bootCounter_.begin(*storage_, cfg_.bootSectorA, cfg_.bootSectorB) != Status::Ok ||
        bootCounter_.incrementAndCommit(activeBoot_) != Status::Ok || activeBoot_ == 0) {
        storageFaulted_ = true;
        ++stats_.storageFaults;
        return Status::Unavailable;
    }
    stats_.activeBoot = activeBoot_;

    const Status scanStatus = scan();
    if (scanStatus != Status::Ok) {
        storageFaulted_ = true;
        ++stats_.storageFaults;
        return scanStatus;
    }
    begun_ = true;
    return Status::Ok;
}

JournalService::IndexEntry* JournalService::findIndex(const RecordId& id) {
    for (auto& e : index_) if (e.valid && e.id == id) return &e;
    return nullptr;
}

const JournalService::IndexEntry* JournalService::findIndex(const RecordId& id) const {
    for (const auto& e : index_) if (e.valid && e.id == id) return &e;
    return nullptr;
}

Status JournalService::scan() {
    if (!storage_) return Status::NotConfigured;
    index_ = {};
    std::memset(sectorSeq_, 0, sizeof(sectorSeq_));
    sectorOrderCounter_ = 1;
    std::size_t idxPos = 0;

    std::uint8_t secBuf[kSectorSize]{};
    auto scanRing = [&](SubRing& sr, RecordKind expectedKind) -> Status {
        int lastNonEmpty = -1;
        std::size_t lastNonEmptyEnd = 0;
        for (std::size_t rel = 0; rel < sr.secCount; ++rel) {
            const std::size_t absSec = sr.startSec + rel;
            if (storage_->read(absSec * kSectorSize, secBuf, kSectorSize) != Status::Ok) return Status::Unavailable;
            std::size_t pos = 0;
            bool secHadValid = false;
            while (pos + kEntryOverhead <= kSectorSize) {
                if (isAllFF(secBuf + pos, kEntryOverhead)) break;
                const std::uint8_t ver = secBuf[pos];
                const std::uint8_t kindByte = secBuf[pos + 1];
                const std::uint16_t payLen = wire::get16(secBuf + pos + 2);
                const std::size_t slotLen = kEntryOverhead + payLen;
                if (ver != kEntryVersion || (kindByte != 1 && kindByte != 2) || payLen > kRecordEncodedMax ||
                    pos + slotLen > kSectorSize) {
                    ++stats_.tornEntriesDiscarded;
                    break;
                }
                const std::uint32_t storedCrc = wire::get32(secBuf + pos + kEntryHeaderSize + payLen);
                const std::uint32_t marker = wire::get32(secBuf + pos + kEntryHeaderSize + payLen + 4);
                const std::uint32_t calcCrc = crc(secBuf + pos, kEntryHeaderSize + payLen);
                if (marker != kCommitMarker) {
                    ++stats_.tornEntriesDiscarded;
                    break;
                }
                if (storedCrc != calcCrc) {
                    ++stats_.crcErrors;
                    pos += slotLen;
                    continue;
                }
                if (idxPos < kMaxIndexSlots) {
                    const NodeId node = wire::get16(secBuf + pos + 4);
                    const BootId boot = wire::get64(secBuf + pos + 6);
                    const std::uint32_t seq = wire::get32(secBuf + pos + 14);
                    const RecordKind rk = (kindByte == 2) ? RecordKind::Event : RecordKind::Telemetry;
                    if (rk == expectedKind) {
                        index_[idxPos++] = {true, false, boot < activeBoot_, rk, {node, boot, seq},
                                            absSec, absSec * kSectorSize + pos, slotLen};
                        ++stats_.committedTotal;
                        secHadValid = true;
                        if (boot == activeBoot_ && seq >= nextSeq_) nextSeq_ = seq + 1;
                    }
                }
                pos += slotLen;
            }
            if (secHadValid) {
                sectorSeq_[absSec - cfg_.ringStartSector] = sectorOrderCounter_++;
                lastNonEmpty = int(rel);
                lastNonEmptyEnd = pos;
            } else if (!isAllFF(secBuf, kSectorSize)) {
                // Corrupt/torn leftover in empty sector: leave untouched until erased on reuse or erase now
                if (storage_->eraseSector(absSec) != Status::Ok) return Status::Unavailable;
                ++stats_.sectorsErased;
            }
        }
        if (lastNonEmpty >= 0) {
            sr.writeSec = std::size_t(lastNonEmpty);
            sr.writeOff = lastNonEmptyEnd;
        } else {
            sr.writeSec = 0;
            sr.writeOff = 0;
            sectorSeq_[sr.startSec - cfg_.ringStartSector] = sectorOrderCounter_++;
        }
        return Status::Ok;
    };

    if (scanRing(eventRing_, RecordKind::Event) != Status::Ok) return Status::Unavailable;
    if (scanRing(telemRing_, RecordKind::Telemetry) != Status::Ok) return Status::Unavailable;
    return Status::Ok;
}

Status JournalService::append(const Record& record, Durability durability, MonoMs nowMs) {
    if (!begun_ || storageFaulted_) return Status::Unavailable;
    if (record.size > kRecordEncodedMax) {
        ++stats_.rejectedOversize;
        return Status::Invalid;
    }
    if (ramCount_ >= kRamQueueCapacity) {
        ++stats_.appendDroppedQueueFull;
        return Status::Full;
    }
    Record copy = record;
    copy.id.node = cfg_.localNode;
    copy.id.boot = activeBoot_;
    copy.id.sequence = nextSeq_++;
    if (copy.id.sequence == 0) copy.id.sequence = nextSeq_++;

    const std::size_t tail = (ramHead_ + ramCount_) % kRamQueueCapacity;
    ramQueue_[tail] = {true, copy, durability, nowMs};
    ++ramCount_;
    if (durability == Durability::Ordinary && !haveOrdinaryPending_) {
        haveOrdinaryPending_ = true;
        lastOrdinaryFlush_ = nowMs;
    }
    return Status::Ok;
}

bool JournalService::sectorHasEntries(std::size_t absSec) const {
    for (const auto& e : index_) if (e.valid && !e.acked && e.sector == absSec) return true;
    return false;
}

bool JournalService::sectorAllAcked(std::size_t absSec) const {
    return !sectorHasEntries(absSec);
}

int JournalService::pickEvictionSector(const SubRing& sr) const {
    // Prefer an already-all-acked sector; otherwise pick the oldest un-acked sector in this sub-ring.
    int oldestAny = -1;
    std::uint32_t minSeq = ~std::uint32_t(0);
    for (std::size_t rel = 0; rel < sr.secCount; ++rel) {
        const std::size_t absSec = sr.startSec + rel;
        if (rel == sr.writeSec) continue;  // do not erase the currently active tail sector unless unavoidable
        if (sectorAllAcked(absSec)) return int(absSec);
        const std::uint32_t s = sectorSeq_[absSec - cfg_.ringStartSector];
        if (s < minSeq) { minSeq = s; oldestAny = int(absSec); }
    }
    return (oldestAny >= 0) ? oldestAny : int(sr.startSec);
}

Status JournalService::reclaimSector(std::size_t absSec, RecordKind kind) {
    for (auto& e : index_) {
        if (e.valid && !e.acked && e.sector == absSec) {
            if (kind == RecordKind::Event) ++stats_.eventsEvictedUnacked;
            else ++stats_.telemetryEvictedUnacked;
        }
        if (e.valid && e.sector == absSec) e = {};
    }
    if (storage_->eraseSector(absSec) != Status::Ok) {
        storageFaulted_ = true;
        ++stats_.storageFaults;
        return Status::Unavailable;
    }
    ++stats_.sectorsErased;
    sectorSeq_[absSec - cfg_.ringStartSector] = sectorOrderCounter_++;
    return Status::Ok;
}

Status JournalService::writeSlotToSubRing(SubRing& sr, const Record& rec, bool historical) {
    const std::size_t need = kEntryOverhead + rec.size;
    if (sr.writeOff + need > kSectorSize) {
        // Move to next sector in sub-ring
        std::size_t nextRel = (sr.writeSec + 1) % sr.secCount;
        std::size_t nextAbs = sr.startSec + nextRel;
        // If next sector is occupied by un-acked data (or not erased FF), reclaim it cleanly.
        std::uint8_t probe[4]{};
        if (storage_->read(nextAbs * kSectorSize, probe, 4) != Status::Ok) {
            storageFaulted_ = true; ++stats_.storageFaults; return Status::Unavailable;
        }
        if (!isAllFF(probe, 4) || sectorHasEntries(nextAbs)) {
            const int chosen = pickEvictionSector(sr);
            nextAbs = std::size_t(chosen);
            nextRel = nextAbs - sr.startSec;
            const Status rs = reclaimSector(nextAbs, rec.kind);
            if (rs != Status::Ok) return rs;
        } else {
            sectorSeq_[nextAbs - cfg_.ringStartSector] = sectorOrderCounter_++;
        }
        sr.writeSec = nextRel;
        sr.writeOff = 0;
    }

    const std::size_t absSec = sr.startSec + sr.writeSec;
    const std::size_t flashOff = absSec * kSectorSize + sr.writeOff;

    std::uint8_t buf[kMaxSlotBytes]{};
    buf[0] = kEntryVersion;
    buf[1] = std::uint8_t(rec.kind);
    wire::put16(buf + 2, rec.size);
    wire::put16(buf + 4, rec.id.node);
    wire::put64(buf + 6, rec.id.boot);
    wire::put32(buf + 14, rec.id.sequence);
    wire::put64(buf + 18, rec.monotonicMs);
    if (rec.size) std::memcpy(buf + kEntryHeaderSize, rec.bytes.data(), rec.size);
    const std::size_t crcLen = kEntryHeaderSize + rec.size;
    wire::put32(buf + crcLen, crc(buf, crcLen));
    wire::put32(buf + crcLen + 4, kCommitMarker);

    // Phase 1: body + CRC; Phase 2: commit marker LAST for torn-write safety.
    if (storage_->write(flashOff, buf, crcLen + 4) != Status::Ok ||
        storage_->write(flashOff + crcLen + 4, buf + crcLen + 4, 4) != Status::Ok) {
        storageFaulted_ = true;
        ++stats_.storageFaults;
        return Status::Unavailable;
    }

    // Track in memory index (find empty or previously acked slot)
    IndexEntry* slot = nullptr;
    for (auto& e : index_) { if (!e.valid) { slot = &e; break; } }
    if (!slot) { for (auto& e : index_) { if (e.acked) { slot = &e; break; } } }
    if (slot) {
        *slot = {true, false, historical, rec.kind, rec.id, absSec, flashOff, need};
    }
    sr.writeOff += need;
    ++stats_.committedTotal;
    return Status::Ok;
}

Status JournalService::service(MonoMs nowMs) {
    if (!begun_) return Status::NotConfigured;
    if (storageFaulted_) return Status::Unavailable;
    if (ramCount_ == 0) return Status::Ok;

    bool hasImmediate = false;
    for (std::size_t i = 0; i < ramCount_; ++i) {
        if (ramQueue_[(ramHead_ + i) % kRamQueueCapacity].durability == Durability::Immediate) {
            hasImmediate = true;
            break;
        }
    }
    const bool ordinaryDue = haveOrdinaryPending_ &&
                             (nowMs >= lastOrdinaryFlush_ ? (nowMs - lastOrdinaryFlush_) >= cfg_.ordinaryFlushMs : true);
    if (!hasImmediate && !ordinaryDue && ramCount_ < kRamQueueCapacity / 2) return Status::Ok;

    std::size_t batch = 0;
    while (ramCount_ > 0 && batch < cfg_.maxBatchPerService) {
        const RamItem item = ramQueue_[ramHead_];
        ramQueue_[ramHead_] = {};
        ramHead_ = (ramHead_ + 1) % kRamQueueCapacity;
        --ramCount_;
        ++batch;

        SubRing& sr = (item.record.kind == RecordKind::Event) ? eventRing_ : telemRing_;
        const Status s = writeSlotToSubRing(sr, item.record, false);
        if (s != Status::Ok) return s;
    }
    if (ramCount_ == 0) haveOrdinaryPending_ = false;
    else if (ordinaryDue) lastOrdinaryFlush_ = nowMs;
    return Status::Ok;
}

bool JournalService::nextPending(PendingRecordView& out, std::size_t& cursor) const {
    out = {};
    if (!begun_) return false;
    // Return oldest un-ACKed entry by index slot scan (ordered oldest->newest across boots/sequences)
    while (cursor < kMaxIndexSlots) {
        const auto& e = index_[cursor++];
        if (!e.valid || e.acked) continue;
        std::uint8_t buf[kMaxSlotBytes]{};
        if (e.slotBytes < kEntryOverhead || e.slotBytes > kMaxSlotBytes ||
            storage_->read(e.offset, buf, e.slotBytes) != Status::Ok) {
            continue;
        }
        const std::uint16_t payLen = wire::get16(buf + 2);
        if (kEntryOverhead + payLen != e.slotBytes ||
            wire::get32(buf + kEntryHeaderSize + payLen) != crc(buf, kEntryHeaderSize + payLen) ||
            wire::get32(buf + kEntryHeaderSize + payLen + 4) != kCommitMarker) {
            continue;
        }
        out.record.id = e.id;
        out.record.kind = e.kind;
        out.record.monotonicMs = wire::get64(buf + 18);
        out.record.size = payLen;
        if (payLen) std::memcpy(out.record.bytes.data(), buf + kEntryHeaderSize, payLen);
        out.isHistorical = e.historical;
        out.handle = cursor;
        return true;
    }
    return false;
}

Status JournalService::commitAck(const HistoryCommitAck& ack) {
    if (!begun_) return Status::NotConfigured;
    // Never release records on bridge receipt; only verified DB commits are accepted.
    if (!ack.fromDatabaseCommit) return Status::SecurityUnavailable;

    if (ack.kind == AckKind::ExplicitIds) {
        if (ack.explicitCount > kAckExplicitMax) return Status::Invalid;
        for (std::size_t i = 0; i < ack.explicitCount; ++i) {
            if (IndexEntry* e = findIndex(ack.explicitIds[i])) {
                if (!e->acked) { e->acked = true; ++stats_.ackedReleased; }
            }
        }
        return Status::Ok;
    }

    if (ack.kind == AckKind::ContiguousRangeWithGaps) {
        if (ack.firstSeq == 0 || ack.lastSeq < ack.firstSeq || ack.gapCount > kAckGapMax) return Status::Invalid;
        auto isGap = [&](std::uint32_t seq) {
            for (std::size_t i = 0; i < ack.gapCount; ++i) if (ack.gaps[i] == seq) return true;
            return false;
        };
        // Reject gapped ACK if ANY sequence in [firstSeq..lastSeq] is missing from journal OR if caller
        // omitted a gap when records exist out of contiguity: verify every non-gap seq we hold is present,
        // and refuse to extend across an unacknowledged missing intermediate record in our held set.
        std::uint32_t highestSafe = ack.lastSeq;
        for (const auto& e : index_) {
            if (!e.valid || e.acked || e.id.node != ack.node || e.id.boot != ack.boot) continue;
            if (e.id.sequence >= ack.firstSeq && e.id.sequence <= ack.lastSeq && isGap(e.id.sequence)) {
                // Gap cannot be committed; keep it and stop contiguous release above any un-listed missing hole.
                if (e.id.sequence <= highestSafe && e.id.sequence > 0) {
                    highestSafe = std::min(highestSafe, e.id.sequence - 1);
                }
            }
        }
        // Also check: for every seq in [firstSeq..lastSeq], if !isGap(seq) and journal does NOT hold
        // seq (and it wasn't previously acked), caller sent an ACK claiming a range containing missing
        // records -> refuse range above the hole!
        for (std::uint64_t s = ack.firstSeq; s <= highestSafe; ++s) {
            const std::uint32_t seq = std::uint32_t(s);
            if (isGap(seq)) { highestSafe = (seq > ack.firstSeq) ? seq - 1 : 0; break; }
            const IndexEntry* held = findIndex({ack.node, ack.boot, seq});
            if (!held) {
                if (seq > ack.firstSeq) highestSafe = seq - 1; else highestSafe = 0;
                break;
            }
        }
        if (highestSafe < ack.firstSeq) return Status::Invalid;
        for (auto& e : index_) {
            if (e.valid && !e.acked && e.id.node == ack.node && e.id.boot == ack.boot &&
                e.id.sequence >= ack.firstSeq && e.id.sequence <= highestSafe && !isGap(e.id.sequence)) {
                e.acked = true;
                ++stats_.ackedReleased;
            }
        }
        return (highestSafe < ack.lastSeq) ? Status::Invalid : Status::Ok;
    }
    return Status::Invalid;
}

static bool decodeSettings(const std::uint8_t b[kSettingsRecSize], std::uint64_t& gen, DurableSettings& s) {
    if (wire::get32(b) != kSettingsMagic) return false;
    if (crc(b, 20) != wire::get32(b + 20)) return false;
    gen = wire::get64(b + 4);
    s.configVersion = wire::get32(b + 12);
    s.reservedFlags = wire::get32(b + 16);
    return true;
}

Status JournalService::saveSettings(const DurableSettings& settings) {
    if (!storage_) return Status::NotConfigured;
    std::uint64_t maxGen = 0;
    std::uint8_t buf[kSettingsRecSize]{};
    DurableSettings dummy{};
    for (std::size_t sec : {cfg_.settingsSectorA, cfg_.settingsSectorB}) {
        if (storage_->read(sec * kSectorSize, buf, kSettingsRecSize) == Status::Ok) {
            std::uint64_t g = 0;
            if (decodeSettings(buf, g, dummy) && g > maxGen) maxGen = g;
        }
    }
    const std::uint64_t nextGen = maxGen + 1;
    const std::size_t targetSec = (nextGen & 1u) ? cfg_.settingsSectorA : cfg_.settingsSectorB;
    if (storage_->eraseSector(targetSec) != Status::Ok) return Status::Unavailable;
    ++stats_.sectorsErased;
    std::uint8_t rec[kSettingsRecSize]{};
    wire::put32(rec, kSettingsMagic);
    wire::put64(rec + 4, nextGen);
    wire::put32(rec + 12, settings.configVersion);
    wire::put32(rec + 16, settings.reservedFlags);
    wire::put32(rec + 20, crc(rec, 20));
    return storage_->write(targetSec * kSectorSize, rec, kSettingsRecSize);
}

Status JournalService::loadSettings(DurableSettings& outSettings) const {
    outSettings = {};
    if (!storage_) return Status::NotConfigured;
    std::uint64_t bestGen = 0;
    bool found = false;
    std::uint8_t buf[kSettingsRecSize]{};
    for (std::size_t sec : {cfg_.settingsSectorA, cfg_.settingsSectorB}) {
        if (storage_->read(sec * kSectorSize, buf, kSettingsRecSize) != Status::Ok) return Status::Unavailable;
        std::uint64_t g = 0; DurableSettings tmp{};
        if (decodeSettings(buf, g, tmp) && (!found || g >= bestGen)) {
            found = true; bestGen = g; outSettings = tmp;
        }
    }
    return found ? Status::Ok : Status::Empty;
}

std::size_t JournalService::countPendingKind(RecordKind k) const {
    std::size_t n = 0;
    for (const auto& e : index_) if (e.valid && !e.acked && e.kind == k) ++n;
    return n;
}

JournalStats JournalService::stats() const {
    JournalStats s = stats_;
    s.pendingTelemetry = std::uint32_t(countPendingKind(RecordKind::Telemetry));
    s.pendingEvents = std::uint32_t(countPendingKind(RecordKind::Event));
    s.queuedRam = std::uint32_t(ramCount_);
    return s;
}

std::uint64_t JournalService::estimatedWearHours(Millis elapsedMs, std::uint32_t enduranceCycles) const {
    if (!elapsedMs || !stats_.sectorsErased) return 0;
    const std::uint64_t budgetErases = std::uint64_t(cfg_.ringSectorCount) * enduranceCycles;
    const double hoursElapsed = double(elapsedMs) / 3600000.0;
    const double ratePerHour = double(stats_.sectorsErased) / hoursElapsed;
    if (ratePerHour <= 0.0) return 0;
    return std::uint64_t(double(budgetErases) / ratePerHour);
}

}  // namespace home::journal
