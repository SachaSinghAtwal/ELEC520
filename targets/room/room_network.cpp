#include "room_network.h"
#include "device_keys.h"
#include "history_wire.h"

#include <Arduino.h>
#include <Preferences.h>
#include <esp_system.h>
#include <esp_wifi.h>

#include <algorithm>
#include <cstring>

namespace {
bool nonzeroBytes(const uint8_t* data, size_t len) {
    return std::any_of(data, data + len, [](uint8_t b) { return b != 0; });
}
}  // namespace

void RoomNetwork::begin(uint16_t node, std::initializer_list<uint8_t> reservedPins,
                        std::initializer_list<uint8_t> defaultLoRaPins, bool enableDefaultLoRa) {
    node_ = node;
    ready_ = link_.begin(node, elec520::keys::kNetworkPmk,
                         elec520::keys::kPeers, elec520::keys::kPeerCount);
    history_.begin(node, link_.boot(), millis(), node == elec520::net::Environment ? 3 : 2);
    if (!ready_) return;

    Preferences settings;
    if (settings.begin("elec520", false)) {
        active_ = settings.getBool("admitted", false);
        storedMembers_ = members_ = settings.getUChar("members", 0) & elec520::net::RoomMask;
        if (settings.getBytesLength("joinKey") == sizeof(secret_) &&
            settings.getBytes("joinKey", secret_, sizeof(secret_)) == sizeof(secret_) &&
            nonzeroBytes(secret_, sizeof(secret_))) {
            usingNvsJoinKey_ = true;
            provisioned_ = esp_wifi_get_mac(WIFI_IF_STA, mac_) == ESP_OK;
        } else if (nonzeroBytes(elec520::keys::kJoinKey, sizeof(secret_))) {
            std::memcpy(secret_, elec520::keys::kJoinKey, sizeof(secret_));
            settings.putBytes("joinKey", secret_, sizeof(secret_));
            usingNvsJoinKey_ = false;
            provisioned_ = esp_wifi_get_mac(WIFI_IF_STA, mac_) == ESP_OK;
        }
        settings.end();
    } else if (nonzeroBytes(elec520::keys::kJoinKey, sizeof(secret_))) {
        std::memcpy(secret_, elec520::keys::kJoinKey, sizeof(secret_));
        usingNvsJoinKey_ = false;
        provisioned_ = esp_wifi_get_mac(WIFI_IF_STA, mac_) == ESP_OK;
    }

    if (radio_.begin(reservedPins, defaultLoRaPins, enableDefaultLoRa)) {
        link_.useFallback(radio_);
    }

    started_ = millis();
    lastAdmission_ = started_ - 2000u + static_cast<uint32_t>(node - 257) * 300u;
}

bool RoomNetwork::tag(uint8_t purpose, const uint8_t* transcript, uint8_t out[32]) {
    constexpr char domain[] = "ELEC520 admission v1";
    uint8_t input[sizeof(domain) + 1 + 40];
    std::memcpy(input, domain, sizeof(domain));
    input[sizeof(domain)] = purpose;
    std::memcpy(input + sizeof(domain) + 1, transcript, 40);
    return roomHmac(secret_, input, sizeof(input), out);
}

void RoomNetwork::input(const uint8_t* data, size_t len, uint32_t now) {
    if (!needsAdmission() || !provisioned_ || len != sizeof(proof_) ||
        std::memcmp(mac_, data, 6) != 0 || readBe(request_ + 10, 8) == 0 ||
        now - started_ >= 45000) {
        return;
    }
    const uint8_t* transcript = data + 7;
    if (readBe(transcript, 2) != node_ || std::memcmp(transcript + 2, mac_, 6) != 0 ||
        std::memcmp(transcript + 8, request_ + 2, 16) != 0) {
        return;
    }
    uint8_t expected[32];
    if (data[6] == 2 && tag('C', transcript, expected) && equalTag(expected, transcript + 40, 32)) {
        std::memcpy(proof_, data, sizeof(proof_));
        proof_[6] = 3;
        haveChallenge_ = tag('P', transcript, proof_ + 47);
        if (haveChallenge_) lastAdmission_ = now - 8500;
    }
    if (data[6] == 4 && haveChallenge_ && std::memcmp(proof_ + 7, transcript, 40) == 0 &&
        tag('G', transcript, expected) && equalTag(expected, transcript + 40, 32)) {
        Preferences settings;
        active_ = settings.begin("elec520", false) && settings.putBool("admitted", true) == 1;
        settings.end();
        if (active_) {
            Serial.printf("[ADMIT] node=%u admitted=1\n", unsigned(node_));
            if (link_.online(elec520::net::Bridge, now)) {
                link_.send(elec520::net::Bridge, elec520::net::Heartbeat, nullptr, 0);
            }
        }
    }
}

bool RoomNetwork::sendAdmissionFrame(uint32_t now, bool preferEspNow) {
    if (now - started_ >= 45000 || readBe(request_ + 10, 8) == 0) {
        writeBe(request_, 2, node_);
        writeBe(request_ + 2, 8, link_.boot());
        esp_fill_random(request_ + 10, 8);
        if (!readBe(request_ + 10, 8)) return false;
        started_ = now;
        haveChallenge_ = false;
    }
    uint8_t packet[146]{};
    const size_t length = haveChallenge_ ? sizeof(proof_) : 25;
    if (haveChallenge_) {
        std::memcpy(packet, proof_, length);
    } else {
        std::memcpy(packet, mac_, 6);
        packet[6] = 1;
        std::memcpy(packet + 7, request_, sizeof(request_));
    }
    if (preferEspNow) {
        return link_.send(elec520::net::Bridge, elec520::net::AdmissionUp, packet, length);
    }
    return link_.admissionTag(elec520::net::Bridge, packet, length, packet + length) &&
           radio_.send(packet, length + elec520::net::AdmissionTagSize);
}

void RoomNetwork::tick(uint32_t now) {
    history_.tick(now);
    if (!ready_) return;
    radio_.tick();

    uint8_t packet[146];
    size_t len = sizeof(packet);
    int rssiDbm = 0;
    float snrDb = 0.0f;
    if (radio_.poll(packet, len, rssiDbm, snrDb)) {
        if (len && packet[0] == 0xf1) {
            if (!link_.acceptFallback(packet, len, rssiDbm, snrDb)) {
                Serial.printf("[LORA][RX_DROP] len=%u first=%02x\n",
                              unsigned(len), unsigned(packet[0]));
            }
        } else {
            input(packet, len, now);
        }
    }

    link_.tick(now);
    const uint16_t current = coordinator(now);
    if (current != lastCoordinator_) {
        Serial.printf("room=%u coordinator=%u\n", unsigned(node_), unsigned(current));
        lastCoordinator_ = current;
    }
    if (node_ == elec520::net::Environment && current == node_ && now - lastBackup_ >= 1000) {
        lastBackup_ = now;
        for (uint16_t dst = elec520::net::FirstRoom; dst < node_; ++dst) {
            send(dst, elec520::net::BackupCoordinator, &members_, 1);
        }
    }

    if (admissionPaused_ || !needsAdmission() || !provisioned_ ||
        !link_.hasPeer(elec520::net::Bridge)) {
        return;
    }
    const bool bridgeEspOnline = link_.online(elec520::net::Bridge, now);
    const int32_t intervalMs = bridgeEspOnline ? 2000 : 8500;
    if (int32_t(now - lastAdmission_) < intervalMs) return;
    if (bridgeEspOnline && sendAdmissionFrame(now, true)) {
        lastAdmission_ = now;
    } else if (radio_.ready() && sendAdmissionFrame(now, false)) {
        lastAdmission_ = now;
    }
}

bool RoomNetwork::poll(PeerMessage& message) {
    while (link_.poll(message)) {
        if (message.node == elec520::net::Bridge &&
            message.kind == elec520::net::AdmissionDown) {
            input(message.data, message.len, millis());
            continue;
        }
        if (message.node == elec520::net::Bridge &&
            message.kind == elec520::net::ScanProbe && message.len == 0) {
            const uint32_t now = millis();
            if (needsAdmission()) {
                lastAdmission_ = now - 8500;
            } else if (allowed()) {
                link_.send(elec520::net::Bridge, elec520::net::Heartbeat, nullptr, 0);
            }
            continue;
        }
        if (message.node == elec520::net::Bridge &&
            message.kind == elec520::net::Membership && message.len == 2 &&
            !((message.data[0] | message.data[1]) & ~elec520::net::RoomMask) &&
            !(message.data[0] & message.data[1])) {
            if (message.data[0] != storedMembers_) {
                Preferences settings;
                if (settings.begin("elec520", false) &&
                    settings.putUChar("members", message.data[0]) == 1) {
                    storedMembers_ = message.data[0];
                }
                settings.end();
            }
            const uint8_t updated = storedMembers_ & message.data[0];
            if (updated != members_) haveBackup_ = false;
            members_ = updated;
            blocked_ = message.data[1];
            haveMembership_ = true;
            lastMembership_ = millis();
            continue;
        }
        if (message.node == elec520::net::Environment &&
            message.kind == elec520::net::BackupCoordinator) {
            if (allowed() && (members_ & elec520::net::roomBit(message.node)) &&
                message.len == 1 && message.data[0] == members_) {
                haveBackup_ = true;
                lastBackup_ = millis();
            }
            continue;
        }
        if (message.node == elec520::net::Bridge &&
            message.kind == elec520::net::HistoryAck && message.len == 12) {
            if (allowed()) {
                history_.acknowledge(node_, readBe(message.data, 8),
                                     static_cast<uint32_t>(readBe(message.data + 8, 4)));
            }
            continue;
        }
        if (directPeer_ && message.node == directPeer_ &&
            !(blocked_ & (elec520::net::roomBit(node_) | elec520::net::roomBit(directPeer_)))) {
            return true;
        }
        if (allowed() && (message.node == elec520::net::Bridge ||
                          (members_ & elec520::net::roomBit(message.node)))) {
            return true;
        }
    }
    return false;
}

void RoomNetwork::flushHistory(uint32_t now) {
    if (!bridgeOnline(now) || now - lastHistory_ < 1500) return;
    lastHistory_ = now;
    elec520::HistoryRecord record;
    if (!history_.oldest(record)) return;
    uint8_t data[96];
    const size_t length = encodeHistory(record, data);
    send(elec520::net::Bridge, elec520::net::HistoryRecord, data, length);
}

bool RoomNetwork::send(uint16_t dst, uint8_t kind, const uint8_t* data, size_t len) {
    return allowed() && (dst == elec520::net::Bridge ||
                         (members_ & elec520::net::roomBit(dst))) &&
           link_.send(dst, kind, data, len);
}

bool RoomNetwork::sendPeer(uint16_t dst, uint8_t kind, const uint8_t* data, size_t len, bool forceLoRa) {
    if (blocked_ & (elec520::net::roomBit(node_) | elec520::net::roomBit(dst))) {
        return false;
    }
    return link_.send(dst, kind, data, len, forceLoRa);
}

uint16_t RoomNetwork::coordinator(uint32_t now) const {
    if (!allowed()) return 0;
    if (bridgeOnline(now)) return elec520::net::Bridge;
    if (now - started_ < 5000) return 0;
    const bool backup = node_ == elec520::net::Environment ||
        (haveBackup_ && now - lastBackup_ < 5000 &&
         link_.online(elec520::net::Environment, now));
    return backup && (members_ & elec520::net::roomBit(elec520::net::Environment))
        ? elec520::net::Environment
        : 0;
}
