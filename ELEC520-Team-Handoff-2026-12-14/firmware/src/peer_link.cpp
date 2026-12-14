// Define how room peers exchange messages and track a live connection. Bench margin note from Liam.
#include "peer_link.h"
#include "lora_link.h"
#include "network_record.h"
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <mbedtls/md.h>
#include <algorithm>
#include <cstring>

extern "C" {
#include <mbedtls/constant_time.h>
}

namespace {
constexpr uint16_t kNodes[] = {1, 257, 258, 259};
constexpr size_t kHeader = 27;
constexpr size_t kTag = 16;
constexpr uint8_t kChannel = 1;

bool nonzero(const uint8_t* data, size_t len) {
    return std::any_of(data, data + len, [](uint8_t byte) { return byte != 0; });
}
}

PeerLink* PeerLink::active_ = nullptr;

bool roomHmac(const uint8_t key[32], const uint8_t* data, size_t size, uint8_t out[32]) {
    const auto* sha = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    return sha && mbedtls_md_hmac(sha, key, 32, data, size, out) == 0;
}

bool equalTag(const uint8_t* left, const uint8_t* right, size_t size) {
    return mbedtls_ct_memcmp(left, right, size) == 0;
}

bool PeerLink::begin(uint16_t node) {
    Preferences settings;
    if (active_ || !settings.begin("elec520")) return false;
    const auto previous = settings.getULong64("boot");
    if (previous == UINT64_MAX || settings.putULong64("boot", previous + 1) != 8) return false;
    boot_ = previous + 1;
    node_ = node;
    uint8_t pmk[16]{};
    if (settings.getBytesLength("pmk") != sizeof(pmk) || settings.getBytes("pmk", pmk, sizeof(pmk)) != sizeof(pmk)
        || !nonzero(pmk, sizeof(pmk))) return false;
    uint8_t index = 0;
    for (const auto other : kNodes) {
        if (other == node) continue;
        if (index == 3) return false;
        char name[8];
        snprintf(name, sizeof(name), "p%u", unsigned(other));
        uint8_t record[38]{};
        if (settings.getBytesLength(name) != sizeof(record) || settings.getBytes(name, record, sizeof(record)) != sizeof(record)) continue;
        if ((record[0] & 1) || !nonzero(record, 6) || !nonzero(record + 6, 32) || peerForMac(record)) continue;
        auto& peer = peers_[index++];
        peer.node = other;
        memcpy(peer.mac, record, 6);
        memcpy(peer.key, record + 6, 32);
    }
    settings.end();
    if (!index || !WiFi.mode(WIFI_STA) || esp_wifi_set_channel(kChannel, WIFI_SECOND_CHAN_NONE) != ESP_OK
        || esp_now_init() != ESP_OK) return false;
    bool ready = esp_now_set_pmk(pmk) == ESP_OK;
    const uint8_t label[] = "ELEC520 ESP-NOW LMK v1";
    for (auto& peer : peers_) {
        if (!ready || !peer.node) break;
        uint8_t derived[32];
        esp_now_peer_info_t info{};
        memcpy(info.peer_addr, peer.mac, 6);
        info.channel = kChannel;
        info.ifidx = WIFI_IF_STA;
        info.encrypt = true;
        ready = roomHmac(peer.key, label, sizeof(label), derived);
        if (ready) {
            memcpy(info.lmk, derived, 16);
            ready = esp_now_add_peer(&info) == ESP_OK;
        }
    }
    if (ready) queue_ = xQueueCreate(8, sizeof(Received));
    if (queue_) active_ = this;
    if (active_ && esp_now_register_recv_cb(receive) == ESP_OK) {
        Serial.printf("ESP-NOW ready node=%u peers=%u station=%s channel=%d\n",
                      unsigned(node), unsigned(index), WiFi.macAddress().c_str(), int(WiFi.channel()));
        return true;
    }
    active_ = nullptr;
    if (queue_) vQueueDelete(queue_);
    queue_ = nullptr;
    esp_now_deinit();
    return false;
}

PeerLink::Peer* PeerLink::find(uint16_t node) {
    if (node) for (auto& peer : peers_) if (peer.node == node) return &peer;
    return nullptr;
}

bool PeerLink::admissionTag(uint16_t node, const uint8_t* data, size_t len, uint8_t* tag) {
    constexpr char domain[] = "ELEC520 LoRa admission v1";
    uint8_t input[sizeof(domain) + 79];
    const auto* peer = find(node);
    if (!peer || len > 79) return false;
    memcpy(input, domain, sizeof(domain));
    memcpy(input + sizeof(domain), data, len);
    uint8_t full[32];
    if (!roomHmac(peer->key, input, sizeof(domain) + len, full)) return false;
    memcpy(tag, full, elec520::net::AdmissionTagSize);
    return true;
}

uint16_t PeerLink::peerForMac(const uint8_t mac[6]) const {
    for (const auto& peer : peers_) if (peer.node && memcmp(peer.mac, mac, 6) == 0) return peer.node;
    return 0;
}

bool PeerLink::peerMac(uint16_t node, uint8_t mac[6]) const {
    for (const auto& peer : peers_) if (node && peer.node == node) {
        memcpy(mac, peer.mac, 6);
        return true;
    }
    return false;
}

bool PeerLink::online(uint16_t node, uint32_t now) const {
    for (const auto& peer : peers_) if (node && peer.node == node)
        return peer.current && now - peer.lastSeen < 5000;
    return false;
}

void PeerLink::receive(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
    if (!active_ || !info || !data || len < int(kHeader + kTag) || len > 139) return;
    Received record{};
    memcpy(record.mac, info->src_addr, 6);
    memcpy(record.bytes, data, size_t(len));
    record.len = uint8_t(len);
    xQueueSend(active_->queue_, &record, 0);
}

bool PeerLink::send(uint16_t dst, uint8_t kind, const uint8_t* data, size_t len) {
    auto* peer = find(dst);
    if (!queue_ || !peer || (kind && !peer->boot) || len > 96 || (len && !data) || sequence_ == UINT32_MAX) return false;
    uint8_t frame[139]{};
    frame[0] = 1;
    frame[1] = kind;
    frame[2] = uint8_t(len);
    writeBe(frame + 3, 2, node_);
    writeBe(frame + 5, 2, dst);
    writeBe(frame + 7, 8, boot_);
    writeBe(frame + 15, 8, kind ? peer->boot : 0);
    writeBe(frame + 23, 4, ++sequence_);
    if (len) memcpy(frame + kHeader, data, len);
    uint8_t tag[32];
    if (!roomHmac(peer->key, frame, kHeader + len, tag)) return false;
    memcpy(frame + kHeader + len, tag, kTag);
    if (fallback_ && dst == elec520::net::Bridge && (kind == elec520::net::EnvironmentReading || kind == elec520::net::RoomState)
        && !online(dst, millis())) {
        uint8_t packet[146]{0xf1};
        esp_wifi_get_mac(WIFI_IF_STA, packet + 1);
        memcpy(packet + 7, frame, kHeader + len + kTag);
        if (fallback_->send(packet, 7 + kHeader + len + kTag)) return true;
    }
    const auto result = esp_now_send(peer->mac, frame, kHeader + len + kTag);
    if (!kind && result != ESP_OK) Serial.printf("ESP-NOW announce error=%d\n", int(result));
    return result == ESP_OK;
}

bool PeerLink::acceptFallback(const uint8_t* data, size_t len) {
    if (!queue_ || !data || len < 7 + kHeader + kTag || len > 146 || data[0] != 0xf1
        || (data[8] != elec520::net::EnvironmentReading && data[8] != elec520::net::RoomState)) return false;
    Received record{};
    record.fallback = true;
    memcpy(record.mac, data + 1, 6);
    memcpy(record.bytes, data + 7, len - 7);
    record.len = uint8_t(len - 7);
    return xQueueSend(queue_, &record, 0) == pdTRUE;
}

bool PeerLink::poll(PeerMessage& message) {
    if (!queue_) return false;
    Received record;
    for (int i = 0; i < 8 && xQueueReceive(queue_, &record, 0) == pdTRUE; ++i) {
        const auto* frame = record.bytes;
        const auto kind = frame[1];
        const auto len = frame[2];
        const auto source = uint16_t(readBe(frame + 3, 2));
        const auto senderBoot = readBe(frame + 7, 8);
        const auto destBoot = readBe(frame + 15, 8);
        const auto seq = uint32_t(readBe(frame + 23, 4));
        auto* peer = find(source);
        if (!peer || memcmp(peer->mac, record.mac, 6) || frame[0] != 1 || readBe(frame + 5, 2) != node_
            || !senderBoot || !seq || len > 96 || kHeader + len + kTag != record.len
            || (!kind && (len || destBoot)) || (kind && destBoot != boot_)) continue;
        uint8_t tag[32];
        if (!roomHmac(peer->key, frame, kHeader + len, tag) || !equalTag(tag, frame + kHeader + len, kTag)
            || senderBoot < peer->boot) continue;
        if (senderBoot > peer->boot) {
            Serial.printf("ESP-NOW verified peer=%u\n", unsigned(source));
            peer->boot = senderBoot;
            peer->sequence = 0;
            peer->current = false;
        }
        if (!kind || seq <= peer->sequence) continue;
        peer->sequence = seq;
        if (!record.fallback) {
            peer->lastSeen = millis();
            peer->current = true;
        }
        message.node = source;
        message.boot = senderBoot;
        message.seq = seq;
        message.kind = kind;
        message.len = len;
        memcpy(message.data, frame + kHeader, len);
        return true;
    }
    return false;
}

void PeerLink::tick(uint32_t now) {
    if (now - announce_ < 1000) return;
    announce_ = now;
    for (const auto& peer : peers_) {
        if (!peer.node) continue;
        send(peer.node, 0, nullptr, 0);
        send(peer.node, elec520::net::Heartbeat, nullptr, 0);
    }
}
