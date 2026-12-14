// Node 4 (N04, ID 260) - Self-contained dummy sensor node (Water Level + Ambient Light)
// Implements ELEC520 encrypted ESP-NOW (PeerLink) and RA-02 SX1278 LoRa fallback.
#include <Arduino.h>
#include <Preferences.h>
#include <SPI.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <mbedtls/md.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" {
#include <mbedtls/constant_time.h>
}

namespace {

constexpr uint16_t kLocalNodeId = 260;  // Node 4
constexpr uint16_t kPeerNodeId = 261;   // Node 5
constexpr uint16_t kBridgeNodeId = 1;   // G01 Bridge
constexpr uint8_t kEspNowChannel = 1;
constexpr uint32_t kSampleIntervalMs = 2000;
constexpr uint32_t kHeartbeatIntervalMs = 1000;
constexpr uint32_t kPeerOnlineTimeoutMs = 5000;
constexpr bool kAllowBenchDefaults = true;

// Confirmed G01 RA-02 pinout on Seeed Studio XIAO ESP32-C6 (433 MHz antenna fitted)
constexpr uint8_t kLoRaSck = 19;   // D8
constexpr uint8_t kLoRaMiso = 20;  // D9
constexpr uint8_t kLoRaMosi = 18;  // D10
constexpr uint8_t kLoRaCs = 23;    // D5
constexpr uint8_t kLoRaReset = 1;  // D1
constexpr uint8_t kLoRaDio0 = 0;   // D0 (reserved; driver polls SX1278 IRQ register)

// Bench fallback credentials (used only if NVS namespace "elec520" is unprovisioned)
constexpr uint8_t kBenchPmk[16] = {
    0x45, 0x4C, 0x45, 0x43, 0x35, 0x32, 0x30, 0x50,
    0x4D, 0x4B, 0x4E, 0x30, 0x34, 0x4E, 0x30, 0x35
};
constexpr uint8_t kPeerNode5Mac[6] = {0xB4, 0x3A, 0x45, 0x8A, 0x8B, 0xFC};
constexpr uint8_t kBenchPairKeyN4N5[32] = {
    0xA4, 0x5E, 0x19, 0x72, 0x8B, 0xC3, 0x40, 0x1F,
    0x6D, 0x91, 0x2A, 0xE7, 0x53, 0x08, 0xB4, 0x7C,
    0x39, 0xD2, 0x61, 0xFA, 0x0E, 0x85, 0x47, 0x9B,
    0xC0, 0x26, 0x5D, 0xAE, 0x71, 0x34, 0x88, 0x15
};

enum MessageKind : uint8_t {
    BootAnnounce = 0,
    EnvironmentReading = 1,
    RoomState = 2,
    Heartbeat = 3,
};

inline uint64_t readBe(const uint8_t* bytes, size_t size) {
    uint64_t value = 0;
    for (size_t i = 0; i < size; ++i) {
        value = (value << 8) | bytes[i];
    }
    return value;
}

inline void writeBe(uint8_t* bytes, size_t size, uint64_t value) {
    while (size) {
        bytes[--size] = static_cast<uint8_t>(value);
        value >>= 8;
    }
}

bool nonzero(const uint8_t* data, size_t len) {
    return std::any_of(data, data + len, [](uint8_t byte) { return byte != 0; });
}

bool roomHmac(const uint8_t key[32], const uint8_t* data, size_t size, uint8_t out[32]) {
    const auto* sha = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    return sha && mbedtls_md_hmac(sha, key, 32, data, size, out) == 0;
}

bool equalTag(const uint8_t* left, const uint8_t* right, size_t size) {
    return mbedtls_ct_memcmp(left, right, size) == 0;
}

void formatMac(const uint8_t mac[6], char out[18]) {
    std::snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x",
                  mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

class LoRaLink {
public:
    static constexpr uint32_t kFrequency = 433920000;
    static constexpr uint32_t kIntervalMs = 8000;
    static constexpr uint32_t kMaximumTxMs = 500;
    static constexpr size_t kMaxPayload = 146;

    bool begin(std::initializer_list<uint8_t> reservedPins,
               std::initializer_list<uint8_t> defaultPins) {
        ready_ = false;
        sending_ = false;

        uint8_t pins[5]{};
        bool ok = false;
        Preferences settings;
        if (settings.begin("elec520", true)) {
            if (settings.getBool("uk433ok", false) &&
                settings.getBytesLength("loraPins") == sizeof(pins) &&
                settings.getBytes("loraPins", pins, sizeof(pins)) == sizeof(pins)) {
                ok = true;
                usingNvs_ = true;
            }
            settings.end();
        }
        if (!ok && kAllowBenchDefaults && defaultPins.size() == sizeof(pins)) {
            std::copy(defaultPins.begin(), defaultPins.end(), pins);
            ok = true;
            usingNvs_ = false;
        }
        if (!ok) return false;

        for (unsigned i = 0; i < sizeof(pins); ++i) {
            if (!digitalPinIsValid(pins[i])) return false;
            if (i != 1 && !digitalPinCanOutput(pins[i])) return false;
            for (const auto reserved : reservedPins) {
                if (pins[i] == reserved) return false;
            }
            for (unsigned j = 0; j < i; ++j) {
                if (pins[i] == pins[j]) return false;
            }
        }

        cs_ = pins[3];
        reset_ = pins[4];
        pinMode(cs_, OUTPUT);
        digitalWrite(cs_, HIGH);
        pinMode(reset_, OUTPUT);
        digitalWrite(reset_, LOW);
        delay(2);
        digitalWrite(reset_, HIGH);
        delay(8);

        SPI.begin(pins[0], pins[1], pins[2], pins[3]);
        if (read(0x42) != 0x12) return false;

        // Enter sleep then LoRa sleep; readback confirms register transition settled.
        write(kRegOpMode, 0x08);
        delay(10);
        write(kRegOpMode, 0x88);
        delay(10);
        if (read(kRegOpMode) != 0x88) return false;

        const auto frf = static_cast<uint32_t>((uint64_t{kFrequency} << 19) / 32000000ULL);
        write(0x06, static_cast<uint8_t>(frf >> 16));
        write(0x07, static_cast<uint8_t>(frf >> 8));
        write(0x08, static_cast<uint8_t>(frf));
        write(0x09, 0x80);  // PA_BOOST, +2 dBm conducted
        write(0x4d, 0x84);  // Default PA DAC
        write(0x1d, 0x72);  // BW 125 kHz, CR 4/5, explicit header
        write(0x1e, 0x74);  // SF7, CRC enabled
        write(0x26, 0x04);  // AGC auto on
        write(0x20, 0x00);
        write(0x21, 0x08);  // Preamble 8 symbols
        write(0x39, 0x12);  // Sync word 0x12
        write(0x0e, 0x00);  // TX FIFO base
        write(0x0f, 0x00);  // RX FIFO base

        write(kRegOpMode, kModeStandby);
        delay(10);
        if (read(kRegOpMode) != kModeStandby) return false;
        write(kRegIrqFlags, 0xff);
        write(kRegOpMode, kModeRxCont);
        delay(10);
        if (read(kRegOpMode) != kModeRxCont) return false;

        ready_ = true;
        sent_ = millis();
        return true;
    }

    void tick() {
        if (!sending_) return;
        const uint8_t irq = read(kRegIrqFlags);
        const uint32_t elapsed = millis() - sent_;
        if (!irq && elapsed < kMaximumTxMs) return;
        if (irq != 0x08 || elapsed < 8 || elapsed >= kMaximumTxMs) {
            stopOnFault(irq);
            return;
        }
        write(kRegOpMode, kModeStandby);
        delay(2);
        write(kRegIrqFlags, 0xff);
        const uint8_t remaining = read(kRegIrqFlags);
        if (remaining || read(kRegOpMode) != kModeStandby) {
            stopOnFault(remaining);
            return;
        }
        write(kRegOpMode, kModeRxCont);
        delay(2);
        const uint8_t postMode = read(kRegOpMode);
        if (postMode != kModeRxCont) {
            stopOnFault(read(kRegIrqFlags));
            return;
        }
        sending_ = false;
        ++txCompleted_;
        Serial.printf("[LORA][TX_DONE] irq=%02x ms=%lu post_mode=%02x\n",
                      unsigned(irq), static_cast<unsigned long>(elapsed), unsigned(postMode));
    }

    bool send(const uint8_t* data, size_t len) {
        if (!ready_ || sending_ || !data || !len || len > kMaxPayload || millis() - sent_ < kIntervalMs) {
            return false;
        }
        write(kRegOpMode, kModeStandby);
        delay(2);
        if (read(kRegOpMode) != kModeStandby || read(0x42) != 0x12) {
            stopOnFault(read(kRegIrqFlags));
            return false;
        }
        write(kRegFifoAddrPtr, 0x00);
        for (size_t i = 0; i < len; ++i) {
            write(kRegFifo, data[i]);
        }
        write(0x22, static_cast<uint8_t>(len));
        write(kRegIrqFlags, 0xff);
        const uint8_t irq = read(kRegIrqFlags);
        if (irq || read(0x22) != len) {
            stopOnFault(irq);
            return false;
        }
        sent_ = millis();
        write(kRegOpMode, 0x8b);
        sending_ = true;
        return true;
    }

    bool poll(uint8_t* data, size_t& len, int& rssiDbm, float& snrDb) {
        if (!ready_ || sending_ || !data) return false;
        const uint8_t flags = read(kRegIrqFlags);
        if (!(flags & 0x40)) return false;
        const uint8_t size = read(0x13);
        const uint8_t hop = read(0x1c);
        const bool valid = (flags & 0x60) == 0x40 && (hop & 0x40) != 0 &&
                           size > 0 && size <= kMaxPayload && size <= len;
        if (valid) {
            write(kRegFifoAddrPtr, read(0x10));
            for (unsigned i = 0; i < size; ++i) {
                data[i] = read(kRegFifo);
            }
            len = size;
            rssiDbm = -164 + static_cast<int>(read(0x1a));
            snrDb = static_cast<int8_t>(read(0x19)) / 4.0f;
            ++rxCompleted_;
        }
        write(kRegIrqFlags, flags);
        return valid;
    }

    bool ready() const { return ready_; }
    bool sending() const { return sending_; }
    bool usingNvs() const { return usingNvs_; }
    uint8_t version() { return cs_ >= 0 ? read(0x42) : 0; }
    uint8_t mode() { return cs_ >= 0 ? read(kRegOpMode) : 0; }
    uint32_t cooldownRemainingMs(uint32_t now) const {
        const uint32_t elapsed = now - sent_;
        return elapsed < kIntervalMs ? (kIntervalMs - elapsed) : 0;
    }
    uint32_t txCompleted() const { return txCompleted_; }
    uint32_t rxCompleted() const { return rxCompleted_; }

private:
    static constexpr uint8_t kRegFifo = 0x00;
    static constexpr uint8_t kRegOpMode = 0x01;
    static constexpr uint8_t kRegFifoAddrPtr = 0x0d;
    static constexpr uint8_t kRegIrqFlags = 0x12;
    static constexpr uint8_t kModeStandby = 0x89;
    static constexpr uint8_t kModeRxCont = 0x8d;

    uint8_t read(uint8_t reg) {
        SPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
        digitalWrite(cs_, LOW);
        SPI.transfer(reg);
        const uint8_t result = SPI.transfer(0);
        digitalWrite(cs_, HIGH);
        SPI.endTransaction();
        return result;
    }

    void write(uint8_t reg, uint8_t value) {
        SPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
        digitalWrite(cs_, LOW);
        SPI.transfer(reg | 0x80);
        SPI.transfer(value);
        digitalWrite(cs_, HIGH);
        SPI.endTransaction();
    }

    void stopOnFault(uint8_t irq) {
        sending_ = false;
        ready_ = false;
        digitalWrite(reset_, LOW);
        delay(10);
        digitalWrite(reset_, HIGH);
        Serial.printf("LoRa disabled after radio fault irq=%02x\n", unsigned(irq));
    }

    int reset_ = -1;
    int cs_ = -1;
    bool ready_ = false;
    bool sending_ = false;
    bool usingNvs_ = false;
    uint32_t sent_ = 0;
    uint32_t txCompleted_ = 0;
    uint32_t rxCompleted_ = 0;
};

struct PeerMessage {
    uint16_t node = 0;
    uint64_t boot = 0;
    uint32_t seq = 0;
    uint8_t kind = 0;
    uint8_t len = 0;
    bool viaLoRa = false;
    int rssiDbm = 0;
    float snrDb = 0.0f;
    uint8_t data[96]{};
};

class PeerLink {
public:
    static constexpr size_t kHeader = 27;
    static constexpr size_t kTag = 16;

    bool begin(uint16_t node, uint16_t benchPeerNode, const uint8_t benchPeerMac[6],
               const uint8_t benchPeerKey[32]) {
        if (active_) return false;
        Preferences settings;
        if (!settings.begin("elec520", false)) return false;

        const uint64_t previous = settings.getULong64("boot", 0);
        if (previous == UINT64_MAX || settings.putULong64("boot", previous + 1) != 8) {
            settings.end();
            return false;
        }
        boot_ = previous + 1;
        node_ = node;

        uint8_t pmk[16]{};
        if (settings.getBytesLength("pmk") == sizeof(pmk) &&
            settings.getBytes("pmk", pmk, sizeof(pmk)) == sizeof(pmk) &&
            nonzero(pmk, sizeof(pmk))) {
            usingNvsKeys_ = true;
        } else if (kAllowBenchDefaults) {
            std::memcpy(pmk, kBenchPmk, sizeof(pmk));
            usingNvsKeys_ = false;
        } else {
            settings.end();
            return false;
        }

        const uint16_t candidates[] = {kBridgeNodeId, benchPeerNode};
        uint8_t index = 0;
        for (const uint16_t other : candidates) {
            if (!other || other == node || index >= 3) continue;
            char name[8];
            std::snprintf(name, sizeof(name), "p%u", unsigned(other));
            uint8_t record[38]{};
            if (settings.getBytesLength(name) == sizeof(record) &&
                settings.getBytes(name, record, sizeof(record)) == sizeof(record) &&
                !(record[0] & 1) && nonzero(record, 6) && nonzero(record + 6, 32) &&
                !peerForMac(record)) {
                auto& peer = peers_[index++];
                peer.node = other;
                std::memcpy(peer.mac, record, 6);
                std::memcpy(peer.key, record + 6, 32);
            }
        }
        settings.end();

        if (!find(benchPeerNode) && kAllowBenchDefaults && index < 3 &&
            !(benchPeerMac[0] & 1) && nonzero(benchPeerMac, 6) && nonzero(benchPeerKey, 32) &&
            !peerForMac(benchPeerMac)) {
            auto& peer = peers_[index++];
            peer.node = benchPeerNode;
            std::memcpy(peer.mac, benchPeerMac, 6);
            std::memcpy(peer.key, benchPeerKey, 32);
        }

        if (!index || !WiFi.mode(WIFI_STA)) return false;
        esp_wifi_set_ps(WIFI_PS_NONE);
        if (esp_wifi_get_mac(WIFI_IF_STA, localMac_) != ESP_OK ||
            esp_wifi_set_channel(kEspNowChannel, WIFI_SECOND_CHAN_NONE) != ESP_OK ||
            esp_now_init() != ESP_OK) {
            return false;
        }

        bool ready = esp_now_set_pmk(pmk) == ESP_OK;
        const uint8_t label[] = "ELEC520 ESP-NOW LMK v1";
        for (auto& peer : peers_) {
            if (!ready || !peer.node) break;
            uint8_t derived[32];
            esp_now_peer_info_t info{};
            std::memcpy(info.peer_addr, peer.mac, 6);
            info.channel = kEspNowChannel;
            info.ifidx = WIFI_IF_STA;
            info.encrypt = true;
            ready = roomHmac(peer.key, label, sizeof(label), derived);
            if (ready) {
                std::memcpy(info.lmk, derived, 16);
                ready = esp_now_add_peer(&info) == ESP_OK;
            }
        }

        if (ready) queue_ = xQueueCreate(12, sizeof(Received));
        if (queue_) active_ = this;
        if (active_ && esp_now_register_recv_cb(receive) == ESP_OK) return true;

        active_ = nullptr;
        if (queue_) vQueueDelete(queue_);
        queue_ = nullptr;
        esp_now_deinit();
        return false;
    }

    void useFallback(LoRaLink& radio) { fallback_ = &radio; }

    void setEspNowPaused(bool paused) {
        espNowPaused_ = paused;
        if (!paused) announce_ = 0;
    }
    bool espNowPaused() const { return espNowPaused_; }

    bool send(uint16_t dst, uint8_t kind, const uint8_t* data, size_t len, bool forceLoRa = false) {
        auto* peer = find(dst);
        if (!queue_ || !peer || (kind && !peer->boot) || len > 96 || (len && !data) ||
            sequence_ == UINT32_MAX) {
            return false;
        }
        uint8_t frame[139]{};
        frame[0] = 1;
        frame[1] = kind;
        frame[2] = static_cast<uint8_t>(len);
        writeBe(frame + 3, 2, node_);
        writeBe(frame + 5, 2, dst);
        writeBe(frame + 7, 8, boot_);
        writeBe(frame + 15, 8, kind ? peer->boot : 0);
        writeBe(frame + 23, 4, ++sequence_);
        if (len) std::memcpy(frame + kHeader, data, len);
        uint8_t tag[32];
        if (!roomHmac(peer->key, frame, kHeader + len, tag)) return false;
        std::memcpy(frame + kHeader + len, tag, kTag);

        const bool eligibleFallback =
            (kind == EnvironmentReading || kind == RoomState) &&
            (forceLoRa || !online(dst, millis()));
        if (fallback_ && eligibleFallback) {
            uint8_t packet[146]{0xf1};
            std::memcpy(packet + 1, localMac_, 6);
            std::memcpy(packet + 7, frame, kHeader + len + kTag);
            if (fallback_->send(packet, 7 + kHeader + len + kTag)) {
                ++loraTxQueued_;
                Serial.printf("[LORA][TX] dst=%u seq=%lu len=%u reason=%s\n",
                              unsigned(dst), static_cast<unsigned long>(sequence_),
                              unsigned(7 + kHeader + len + kTag),
                              forceLoRa ? "manual" : "espnow_fallback");
                return true;
            }
            if (forceLoRa || espNowPaused_) return false;
        }
        if (espNowPaused_) return false;
        if (esp_now_send(peer->mac, frame, kHeader + len + kTag) == ESP_OK) {
            if (kind) ++espTx_;
            return true;
        }
        return false;
    }

    bool acceptFallback(const uint8_t* data, size_t len, int rssiDbm, float snrDb) {
        if (!queue_ || !data || len < 7 + kHeader + kTag || len > 146 || data[0] != 0xf1 ||
            (data[8] != EnvironmentReading && data[8] != RoomState)) {
            return false;
        }
        Received record{};
        record.fallback = true;
        record.rssiDbm = rssiDbm;
        record.snrDb = snrDb;
        std::memcpy(record.mac, data + 1, 6);
        std::memcpy(record.bytes, data + 7, len - 7);
        record.len = static_cast<uint8_t>(len - 7);
        return xQueueSend(queue_, &record, 0) == pdTRUE;
    }

    bool poll(PeerMessage& message) {
        if (!queue_) return false;
        Received record;
        for (int i = 0; i < 12 && xQueueReceive(queue_, &record, 0) == pdTRUE; ++i) {
            if (espNowPaused_ && !record.fallback) continue;
            const auto* frame = record.bytes;
            const uint8_t kind = frame[1];
            const uint8_t len = frame[2];
            const auto source = static_cast<uint16_t>(readBe(frame + 3, 2));
            const uint64_t senderBoot = readBe(frame + 7, 8);
            const uint64_t destBoot = readBe(frame + 15, 8);
            const auto seq = static_cast<uint32_t>(readBe(frame + 23, 4));
            auto* peer = find(source);
            if (!peer || std::memcmp(peer->mac, record.mac, 6) != 0 || frame[0] != 1 ||
                readBe(frame + 5, 2) != node_ || !senderBoot || !seq || len > 96 ||
                kHeader + len + kTag != record.len ||
                (!kind && (len || destBoot)) || (kind && destBoot != boot_)) {
                ++authRejected_;
                continue;
            }
            uint8_t tag[32];
            if (!roomHmac(peer->key, frame, kHeader + len, tag) ||
                !equalTag(tag, frame + kHeader + len, kTag) || senderBoot < peer->boot) {
                ++authRejected_;
                continue;
            }
            if (senderBoot > peer->boot) {
                peer->boot = senderBoot;
                peer->sequence = 0;
                peer->current = false;
            }
            if (!kind || seq <= peer->sequence) continue;
            peer->sequence = seq;
            if (record.fallback) {
                ++loraRx_;
            } else {
                peer->lastSeen = millis();
                peer->current = true;
                ++espRx_;
            }
            message.node = source;
            message.boot = senderBoot;
            message.seq = seq;
            message.kind = kind;
            message.len = len;
            message.viaLoRa = record.fallback;
            message.rssiDbm = record.rssiDbm;
            message.snrDb = record.snrDb;
            std::memcpy(message.data, frame + kHeader, len);
            return true;
        }
        return false;
    }

    void tick(uint32_t now) {
        if (espNowPaused_ || now - announce_ < kHeartbeatIntervalMs) return;
        announce_ = now;
        for (const auto& peer : peers_) {
            if (!peer.node) continue;
            send(peer.node, BootAnnounce, nullptr, 0);
            send(peer.node, Heartbeat, nullptr, 0);
        }
    }

    bool hasPeer(uint16_t node) const {
        for (const auto& peer : peers_) {
            if (peer.node == node) return true;
        }
        return false;
    }

    bool online(uint16_t node, uint32_t now) const {
        for (const auto& peer : peers_) {
            if (node && peer.node == node) {
                return peer.current && now - peer.lastSeen < kPeerOnlineTimeoutMs;
            }
        }
        return false;
    }

    uint64_t peerBoot(uint16_t node) const {
        for (const auto& peer : peers_) {
            if (node && peer.node == node) return peer.boot;
        }
        return 0;
    }

    uint16_t peerForMac(const uint8_t mac[6]) const {
        for (const auto& peer : peers_) {
            if (peer.node && std::memcmp(peer.mac, mac, 6) == 0) return peer.node;
        }
        return 0;
    }

    uint64_t boot() const { return boot_; }
    const uint8_t* localMac() const { return localMac_; }
    bool usingNvsKeys() const { return usingNvsKeys_; }
    uint32_t espTx() const { return espTx_; }
    uint32_t espRx() const { return espRx_; }
    uint32_t loraTxQueued() const { return loraTxQueued_; }
    uint32_t loraRx() const { return loraRx_; }
    uint32_t authRejected() const { return authRejected_; }

private:
    struct Peer {
        uint16_t node = 0;
        uint8_t mac[6]{};
        uint8_t key[32]{};
        uint64_t boot = 0;
        uint32_t sequence = 0;
        uint32_t lastSeen = 0;
        bool current = false;
    };

    struct Received {
        uint8_t mac[6]{};
        uint8_t len = 0;
        uint8_t bytes[139]{};
        bool fallback = false;
        int rssiDbm = 0;
        float snrDb = 0.0f;
    };

    static PeerLink* active_;

    static void receive(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
        if (!active_ || active_->espNowPaused_ || !info || !data ||
            len < int(kHeader + kTag) || len > 139) {
            return;
        }
        Received record{};
        std::memcpy(record.mac, info->src_addr, 6);
        std::memcpy(record.bytes, data, size_t(len));
        record.len = static_cast<uint8_t>(len);
        xQueueSend(active_->queue_, &record, 0);
    }

    Peer* find(uint16_t node) {
        if (node) {
            for (auto& peer : peers_) {
                if (peer.node == node) return &peer;
            }
        }
        return nullptr;
    }

    Peer peers_[3]{};
    QueueHandle_t queue_ = nullptr;
    uint16_t node_ = 0;
    uint64_t boot_ = 0;
    uint32_t sequence_ = 0;
    uint32_t announce_ = 0;
    uint8_t localMac_[6]{};
    LoRaLink* fallback_ = nullptr;
    bool usingNvsKeys_ = false;
    bool espNowPaused_ = false;
    uint32_t espTx_ = 0;
    uint32_t espRx_ = 0;
    uint32_t loraTxQueued_ = 0;
    uint32_t loraRx_ = 0;
    uint32_t authRejected_ = 0;
};

PeerLink* PeerLink::active_ = nullptr;

PeerLink peerLink;
LoRaLink lora;
bool espNowReady = false;
bool loraReady = false;
uint32_t lastSampleMs = 0;
uint32_t sampleCounter = 0;
int32_t waterLevelCentiPct = 5500;
int16_t ambientLightLux = 420;
char serialLine[64]{};
size_t serialLen = 0;

void sampleDummySensors(uint32_t now) {
    // Smooth deterministic waveform: Water Level 35.00%..85.00%, Ambient Light 320..620 lx.
    const double phase = static_cast<double>(sampleCounter++) * 0.35;
    waterLevelCentiPct = static_cast<int32_t>(std::lround(6000.0 + 2500.0 * std::sin(phase)));
    ambientLightLux = static_cast<int16_t>(std::lround(470.0 + 150.0 * std::cos(phase * 0.7)));
    Serial.printf("[SENSOR] node=%u ms=%lu water_level=%.2f%% (%ld centi-pct) light=%d lx\n",
                  unsigned(kLocalNodeId), static_cast<unsigned long>(now),
                  waterLevelCentiPct / 100.0, static_cast<long>(waterLevelCentiPct),
                  int(ambientLightLux));
}

void buildEnvironmentRecord(uint8_t record[9]) {
    record[0] = 0x03;  // valid bits for sensor 1 and sensor 2
    writeBe(record + 1, 4, static_cast<uint32_t>(waterLevelCentiPct));
    writeBe(record + 5, 2, static_cast<uint16_t>(ambientLightLux));
    writeBe(record + 7, 2, 0);
}

void transmitReading(bool forceLoRa = false) {
    uint8_t record[9]{};
    buildEnvironmentRecord(record);
    const bool sentPeer = peerLink.send(kPeerNodeId, EnvironmentReading, record, sizeof(record), forceLoRa);
    if (!forceLoRa && peerLink.hasPeer(kBridgeNodeId)) {
        peerLink.send(kBridgeNodeId, EnvironmentReading, record, sizeof(record), false);
    }
    if (forceLoRa && !sentPeer) {
        Serial.printf("[LORA][TX] skipped peer_boot=%llu cooldown_ms=%lu ready=%d\n",
                      static_cast<unsigned long long>(peerLink.peerBoot(kPeerNodeId)),
                      static_cast<unsigned long>(lora.cooldownRemainingMs(millis())),
                      lora.ready());
    }
}

void logReceivedMessage(const PeerMessage& msg) {
    if (msg.kind == Heartbeat) return;
    if (msg.kind == EnvironmentReading && msg.len == 9) {
        const uint8_t valid = msg.data[0];
        const auto raw1 = static_cast<int32_t>(readBe(msg.data + 1, 4));
        const auto raw2 = static_cast<int16_t>(readBe(msg.data + 5, 2));
        const char* transport = msg.viaLoRa ? "LORA" : "ESPNOW";
        if (msg.node == 261) {
            if (msg.viaLoRa) {
                Serial.printf("[RX][%s] from=%u boot=%llu seq=%lu valid=0x%02x temp=%.2f C co2=%d ppm rssi=%d dBm snr=%.2f dB\n",
                              transport, unsigned(msg.node), static_cast<unsigned long long>(msg.boot),
                              static_cast<unsigned long>(msg.seq), unsigned(valid),
                              raw1 / 100.0, int(raw2), msg.rssiDbm, double(msg.snrDb));
            } else {
                Serial.printf("[RX][%s] from=%u boot=%llu seq=%lu valid=0x%02x temp=%.2f C co2=%d ppm\n",
                              transport, unsigned(msg.node), static_cast<unsigned long long>(msg.boot),
                              static_cast<unsigned long>(msg.seq), unsigned(valid),
                              raw1 / 100.0, int(raw2));
            }
        } else {
            Serial.printf("[RX][%s] from=%u boot=%llu seq=%lu valid=0x%02x v1=%ld v2=%d\n",
                          transport, unsigned(msg.node), static_cast<unsigned long long>(msg.boot),
                          static_cast<unsigned long>(msg.seq), unsigned(valid),
                          static_cast<long>(raw1), int(raw2));
        }
    }
}

void printStatus(uint32_t now) {
    char macStr[18];
    formatMac(peerLink.localMac(), macStr);
    Serial.printf(
        "[STATUS] node=%u mac=%s boot=%llu espnow_ready=%d espnow_paused=%d "
        "peer=%u peer_online=%d peer_boot=%llu lora_ready=%d lora_ver=%02x lora_mode=%02x "
        "esp_tx=%lu esp_rx=%lu lora_tx=%lu lora_tx_done=%lu lora_rx=%lu auth_rej=%lu "
        "water_centi_pct=%ld light_lx=%d\n",
        unsigned(kLocalNodeId), macStr, static_cast<unsigned long long>(peerLink.boot()),
        espNowReady, peerLink.espNowPaused(), unsigned(kPeerNodeId),
        peerLink.online(kPeerNodeId, now), static_cast<unsigned long long>(peerLink.peerBoot(kPeerNodeId)),
        lora.ready(), unsigned(lora.version()), unsigned(lora.mode()),
        static_cast<unsigned long>(peerLink.espTx()), static_cast<unsigned long>(peerLink.espRx()),
        static_cast<unsigned long>(peerLink.loraTxQueued()), static_cast<unsigned long>(lora.txCompleted()),
        static_cast<unsigned long>(peerLink.loraRx()), static_cast<unsigned long>(peerLink.authRejected()),
        static_cast<long>(waterLevelCentiPct), int(ambientLightLux));
}

void handleCommand(const char* cmd, uint32_t now) {
    if (std::strcmp(cmd, "status") == 0) {
        printStatus(now);
    } else if (std::strcmp(cmd, "pause_espnow") == 0) {
        peerLink.setEspNowPaused(true);
        Serial.println("[CMD] espnow_paused=1");
    } else if (std::strcmp(cmd, "resume_espnow") == 0) {
        peerLink.setEspNowPaused(false);
        Serial.println("[CMD] espnow_paused=0");
    } else if (std::strcmp(cmd, "lora_tx") == 0) {
        sampleDummySensors(now);
        transmitReading(true);
    } else if (std::strcmp(cmd, "espnow_tx") == 0) {
        sampleDummySensors(now);
        transmitReading(false);
    } else if (cmd[0] != '\0') {
        Serial.printf("[CMD] unknown=%s (commands: status, pause_espnow, resume_espnow, lora_tx, espnow_tx)\n", cmd);
    }
}

void pollSerialCommands(uint32_t now) {
    while (Serial.available() > 0) {
        const int ch = Serial.read();
        if (ch < 0) break;
        if (ch == '\r' || ch == '\n') {
            if (serialLen > 0) {
                serialLine[serialLen] = '\0';
                handleCommand(serialLine, now);
                serialLen = 0;
            }
        } else if (serialLen + 1 < sizeof(serialLine)) {
            serialLine[serialLen++] = static_cast<char>(ch);
        }
    }
}

}  // namespace

void setup() {
    Serial.begin(115200);
    delay(200);

    espNowReady = peerLink.begin(kLocalNodeId, kPeerNodeId, kPeerNode5Mac, kBenchPairKeyN4N5);
    loraReady = lora.begin({kLoRaDio0}, {kLoRaSck, kLoRaMiso, kLoRaMosi, kLoRaCs, kLoRaReset});
    if (loraReady) {
        peerLink.useFallback(lora);
    }

    char macStr[18];
    formatMac(peerLink.localMac(), macStr);
    Serial.printf("[BOOT] node=N04 id=%u mac=%s boot=%llu espnow_ready=%d key_src=%s lora_ready=%d lora_src=%s lora_ver=%02x lora_mode=%02x\n",
                  unsigned(kLocalNodeId), macStr, static_cast<unsigned long long>(peerLink.boot()),
                  espNowReady, peerLink.usingNvsKeys() ? "nvs" : "bench",
                  loraReady, lora.usingNvs() ? "nvs" : "bench",
                  unsigned(lora.version()), unsigned(lora.mode()));
}

void loop() {
    const uint32_t now = millis();
    pollSerialCommands(now);

    if (loraReady) {
        lora.tick();
        uint8_t loraPacket[146]{};
        size_t loraLen = sizeof(loraPacket);
        int rssiDbm = 0;
        float snrDb = 0.0f;
        if (lora.poll(loraPacket, loraLen, rssiDbm, snrDb)) {
            if (!peerLink.acceptFallback(loraPacket, loraLen, rssiDbm, snrDb)) {
                Serial.printf("[LORA][RX_DROP] len=%u first=%02x\n",
                              unsigned(loraLen), loraLen ? unsigned(loraPacket[0]) : 0);
            }
        }
    }

    if (espNowReady) {
        peerLink.tick(now);
        PeerMessage msg;
        for (unsigned i = 0; i < 6 && peerLink.poll(msg); ++i) {
            logReceivedMessage(msg);
        }
    }

    if (now - lastSampleMs >= kSampleIntervalMs) {
        lastSampleMs = now;
        sampleDummySensors(now);
        if (espNowReady) {
            transmitReading(false);
        }
    }

    delay(2);
}
