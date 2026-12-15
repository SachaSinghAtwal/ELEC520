#include "peer_link.h"
#include "lora_link.h"
#include "network_record.h"

#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <mbedtls/md.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

extern "C" {
#include <mbedtls/constant_time.h>
}

namespace {
constexpr uint16_t kAllNodes[] = {1, 257, 258, 259, 260, 261};
constexpr size_t kHeader = 27;
constexpr size_t kTag = 16;
constexpr uint8_t kChannel = 1;

bool nonzero(const uint8_t* data, size_t len) {
    return std::any_of(data, data + len, [](uint8_t byte) { return byte != 0; });
}
}  // namespace

PeerLink* PeerLink::active_ = nullptr;

bool roomHmac(const uint8_t key[32], const uint8_t* data, size_t size, uint8_t out[32]) {
    const auto* sha = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    return sha && mbedtls_md_hmac(sha, key, 32, data, size, out) == 0;
}

bool equalTag(const uint8_t* left, const uint8_t* right, size_t size) {
    return mbedtls_ct_memcmp(left, right, size) == 0;
}

bool PeerLink::begin(uint16_t node, const uint8_t staticPmk[16],
                     const elec520::keys::PeerKeyEntry* staticPeers, size_t staticPeerCount,
                     uint32_t keyGeneration) {
    Preferences settings;
    if (active_ || !settings.begin("elec520", false)) return false;

    const auto previous = settings.getULong64("boot", 0);
    if (previous == UINT64_MAX || settings.putULong64("boot", previous + 1) != 8) {
        settings.end();
        return false;
    }
    boot_ = previous + 1;
    node_ = node;
    keyGeneration_ = keyGeneration;

    const bool rotated = keyGeneration != 0 && settings.getUInt("keyGen", 0) != keyGeneration;
    if (rotated) {
        settings.remove("pmk");
        settings.remove("joinKey");
        settings.remove("admitted");
        settings.remove("members");
        for (const auto other : kAllNodes) {
            char name[8];
            std::snprintf(name, sizeof(name), "p%u", unsigned(other));
            settings.remove(name);
        }
        if (staticPmk && nonzero(staticPmk, 16)) {
            settings.putBytes("pmk", staticPmk, 16);
        }
        if (staticPeers) {
            for (size_t i = 0; i < staticPeerCount; ++i) {
                const auto& entry = staticPeers[i];
                if (entry.node == 0 || entry.node == node) continue;
                if ((entry.mac[0] & 1) || !nonzero(entry.mac, 6) || !nonzero(entry.key, 32)) continue;
                char name[8];
                std::snprintf(name, sizeof(name), "p%u", unsigned(entry.node));
                uint8_t record[38]{};
                std::memcpy(record, entry.mac, 6);
                std::memcpy(record + 6, entry.key, 32);
                settings.putBytes(name, record, sizeof(record));
            }
        }
        settings.putUInt("keyGen", keyGeneration);
    }

    uint8_t pmk[16]{};
    if (!rotated && settings.getBytesLength("pmk") == sizeof(pmk) &&
        settings.getBytes("pmk", pmk, sizeof(pmk)) == sizeof(pmk) &&
        nonzero(pmk, sizeof(pmk))) {
        usingNvsKeys_ = true;
    } else if (staticPmk && nonzero(staticPmk, sizeof(pmk))) {
        std::memcpy(pmk, staticPmk, sizeof(pmk));
        usingNvsKeys_ = false;
    } else {
        settings.end();
        return false;
    }

    uint8_t index = 0;
    if (!rotated) {
        for (const auto other : kAllNodes) {
            if (other == node || index >= kMaxPeers) continue;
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
    }
    settings.end();

    if (staticPeers) {
        for (size_t i = 0; i < staticPeerCount && index < kMaxPeers; ++i) {
            const auto& entry = staticPeers[i];
            if (entry.node == 0 || entry.node == node || find(entry.node)) continue;
            if ((entry.mac[0] & 1) || !nonzero(entry.mac, 6) ||
                !nonzero(entry.key, 32) || peerForMac(entry.mac)) {
                continue;
            }
            auto& peer = peers_[index++];
            peer.node = entry.node;
            std::memcpy(peer.mac, entry.mac, 6);
            std::memcpy(peer.key, entry.key, 32);
        }
    }

    if (!index || !WiFi.mode(WIFI_STA)) return false;
    esp_wifi_set_ps(WIFI_PS_NONE);
    if (esp_wifi_get_mac(WIFI_IF_STA, localMac_) != ESP_OK ||
        esp_wifi_set_channel(kChannel, WIFI_SECOND_CHAN_NONE) != ESP_OK ||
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
        info.channel = kChannel;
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

PeerLink::Peer* PeerLink::find(uint16_t node) {
    if (node) {
        for (auto& peer : peers_) {
            if (peer.node == node) return &peer;
        }
    }
    return nullptr;
}

bool PeerLink::admissionTag(uint16_t node, const uint8_t* data, size_t len, uint8_t* tag) {
    constexpr char domain[] = "ELEC520 LoRa admission v1";
    uint8_t input[sizeof(domain) + 79];
    const auto* peer = find(node);
    if (!peer || len > 79) return false;
    std::memcpy(input, domain, sizeof(domain));
    std::memcpy(input + sizeof(domain), data, len);
    uint8_t full[32];
    if (!roomHmac(peer->key, input, sizeof(domain) + len, full)) return false;
    std::memcpy(tag, full, elec520::net::AdmissionTagSize);
    return true;
}

uint16_t PeerLink::peerForMac(const uint8_t mac[6]) const {
    for (const auto& peer : peers_) {
        if (peer.node && std::memcmp(peer.mac, mac, 6) == 0) return peer.node;
    }
    return 0;
}

bool PeerLink::peerMac(uint16_t node, uint8_t mac[6]) const {
    for (const auto& peer : peers_) {
        if (node && peer.node == node) {
            std::memcpy(mac, peer.mac, 6);
            return true;
        }
    }
    return false;
}

bool PeerLink::hasPeer(uint16_t node) const {
    for (const auto& peer : peers_) {
        if (node && peer.node == node) return true;
    }
    return false;
}

uint64_t PeerLink::peerBoot(uint16_t node) const {
    for (const auto& peer : peers_) {
        if (node && peer.node == node) return peer.boot;
    }
    return 0;
}

bool PeerLink::online(uint16_t node, uint32_t now) const {
    for (const auto& peer : peers_) {
        if (node && peer.node == node) {
            return peer.current && now - peer.lastSeen < 5000;
        }
    }
    return false;
}

void PeerLink::setEspNowPaused(bool paused) {
    espNowPaused_ = paused;
    if (!paused) announce_ = 0;
}

void PeerLink::receive(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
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

bool PeerLink::send(uint16_t dst, uint8_t kind, const uint8_t* data, size_t len, bool forceLoRa) {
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

    const bool fallbackEligible =
        (kind == elec520::net::EnvironmentReading || kind == elec520::net::RoomState) &&
        (forceLoRa || !online(dst, millis()));
    if (fallback_ && fallbackEligible) {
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

bool PeerLink::acceptFallback(const uint8_t* data, size_t len, int rssiDbm, float snrDb) {
    if (!queue_ || !data || len < 7 + kHeader + kTag || len > 146 || data[0] != 0xf1 ||
        (data[8] != elec520::net::EnvironmentReading && data[8] != elec520::net::RoomState)) {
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

bool PeerLink::poll(PeerMessage& message) {
    if (!queue_) return false;
    Received record;
    for (int i = 0; i < 12 && xQueueReceive(queue_, &record, 0) == pdTRUE; ++i) {
        if (espNowPaused_ && !record.fallback) continue;
        const auto* frame = record.bytes;
        const auto kind = frame[1];
        const auto len = frame[2];
        const auto source = static_cast<uint16_t>(readBe(frame + 3, 2));
        const auto senderBoot = readBe(frame + 7, 8);
        const auto destBoot = readBe(frame + 15, 8);
        const auto seq = static_cast<uint32_t>(readBe(frame + 23, 4));
        auto* peer = find(source);
        const auto reportJoin = [&]() {
            if (!onDeniedJoin || record.fallback || frame[0] != 1 ||
                kind != elec520::net::AdmissionUp || readBe(frame + 5, 2) != node_ ||
                !senderBoot || !seq || kHeader + len + kTag != record.len) return;
            const auto* body = frame + kHeader;
            if (((len == 25 && body[6] == 1) || (len == 79 && body[6] == 3)) &&
                readBe(body + 7, 2) == source && !std::memcmp(record.mac, body, 6)) {
                onDeniedJoin(source, record.mac, true);
            }
        };
        if (!peer || std::memcmp(peer->mac, record.mac, 6) != 0 || frame[0] != 1 ||
            readBe(frame + 5, 2) != node_ || !senderBoot || !seq || len > 96 ||
            kHeader + len + kTag != record.len ||
            (!kind && (len || destBoot)) || (kind && destBoot != boot_)) {
            if (!peer || std::memcmp(peer->mac, record.mac, 6)) reportJoin();
            ++authRejected_;
            continue;
        }
        uint8_t tag[32];
        if (!roomHmac(peer->key, frame, kHeader + len, tag) ||
            !equalTag(tag, frame + kHeader + len, kTag)) {
            reportJoin();
            ++authRejected_;
            continue;
        }
        if (senderBoot < peer->boot) {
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

void PeerLink::tick(uint32_t now) {
    if (espNowPaused_ || now - announce_ < 1000) return;
    announce_ = now;
    for (const auto& peer : peers_) {
        if (!peer.node) continue;
        send(peer.node, 0, nullptr, 0);
        send(peer.node, elec520::net::Heartbeat, nullptr, 0);
    }
}
