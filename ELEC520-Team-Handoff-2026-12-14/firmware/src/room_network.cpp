// Choose the next hop and respect room membership. Bench margin note from Sacha.
#include "room_network.h"
#include "../../targets/N03/pins.hpp"
#include "history_wire.h"
#include <Arduino.h>
#include <Preferences.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <cstring>

void RoomNetwork::begin(uint16_t node, std::initializer_list<uint8_t> reservedPins) {
    node_ = node;
    ready_ = link_.begin(node);
    if (!ready_) Serial.println("Room peer setup failed");
    history_.begin(node, link_.boot(), millis(), node == elec520::net::Environment ? 3 : 2);
    if (!ready_) return;
    Preferences settings;
    if (!settings.begin("elec520", true)) return;
    active_ = settings.getBool("admitted");
    Serial.printf("Room admitted=%d\n", int(active_));
    storedMembers_ = members_ = settings.getUChar("members") & elec520::net::RoomMask;
    provisioned_ = settings.getBytesLength("joinKey") == sizeof(secret_) &&
        settings.getBytes("joinKey", secret_, sizeof(secret_)) == sizeof(secret_) &&
        esp_wifi_get_mac(WIFI_IF_STA, mac_) == ESP_OK;
    settings.end();
    bool radioReady;
    if (node == elec520::net::Environment) {
        using namespace n03::pins;
        radioReady = radio_.begin(reservedPins, {kLoRaSck, kLoRaMiso, kLoRaMosi, kLoRaCs, kLoRaReset});
    } else {
        radioReady = radio_.begin(reservedPins);
    }
    if (radioReady) link_.useFallback(radio_);
    started_ = millis();
    lastAdmission_ = started_ + uint32_t(node - 257) * 1900;
}

bool RoomNetwork::tag(uint8_t purpose, const uint8_t* transcript, uint8_t out[32]) {
    constexpr char domain[] = "ELEC520 admission v1";
    uint8_t input[sizeof(domain) + 1 + 40];
    memcpy(input, domain, sizeof(domain));
    input[sizeof(domain)] = purpose;
    memcpy(input + sizeof(domain) + 1, transcript, 40);
    return roomHmac(secret_, input, sizeof(input), out);
}

void RoomNetwork::input(const uint8_t* data, size_t len, uint32_t now) {
    if (!needsAdmission() || !provisioned_ || len != sizeof(proof_) || memcmp(mac_, data, 6) ||
        readBe(request_ + 10, 8) == 0 || now - started_ >= 45000) return;
    const uint8_t* transcript = data + 7;
    if (readBe(transcript, 2) != node_ || memcmp(transcript + 2, mac_, 6) ||
        memcmp(transcript + 8, request_ + 2, 16)) return;
    uint8_t expected[32];
    if (data[6] == 2 && tag('C', transcript, expected) && equalTag(expected, transcript + 40, 32)) {
        memcpy(proof_, data, sizeof(proof_));
        proof_[6] = 3;
        haveChallenge_ = tag('P', transcript, proof_ + 47);
    }
    if (data[6] == 4 && haveChallenge_ && memcmp(proof_ + 7, transcript, 40) == 0 &&
        tag('G', transcript, expected) && equalTag(expected, transcript + 40, 32)) {
        Preferences settings;
        active_ = settings.begin("elec520") && settings.putBool("admitted", true) == 1;
    }
}

void RoomNetwork::tick(uint32_t now) {
    history_.tick(now);
    if (!ready_) return;
    radio_.tick();
    uint8_t packet[146];
    size_t len = sizeof(packet);
    if (radio_.poll(packet, len)) input(packet, len, now);
    link_.tick(now);
    const uint16_t current = coordinator(now);
    if (current != lastCoordinator_) {
        Serial.printf("room=%u coordinator=%u\n", unsigned(node_), unsigned(current));
        lastCoordinator_ = current;
    }
    if (node_ == elec520::net::Environment && current == node_ && now - lastBackup_ >= 1000) {
        lastBackup_ = now;
        for (uint16_t dst = elec520::net::FirstRoom; dst < node_; ++dst)
            send(dst, elec520::net::BackupCoordinator, &members_, 1);
    }
    if (!needsAdmission() || !provisioned_ || int32_t(now - lastAdmission_) < 8500) return;
    if (now - started_ >= 45000 || readBe(request_ + 10, 8) == 0) {
        writeBe(request_, 2, node_);
        writeBe(request_ + 2, 8, link_.boot());
        esp_fill_random(request_ + 10, 8);
        if (!readBe(request_ + 10, 8)) return;
        started_ = now;
        haveChallenge_ = false;
    }
    const size_t length = haveChallenge_ ? sizeof(proof_) : 25;
    if (haveChallenge_) {
        memcpy(packet, proof_, length);
    } else {
        memcpy(packet, mac_, 6);
        packet[6] = 1;
        memcpy(packet + 7, request_, sizeof(request_));
    }
    if (link_.admissionTag(elec520::net::Bridge, packet, length, packet + length)
        && radio_.send(packet, length + elec520::net::AdmissionTagSize)) lastAdmission_ = now;
}

bool RoomNetwork::poll(PeerMessage& message) {
    while (link_.poll(message)) {
        if (message.node == elec520::net::Bridge && message.kind == elec520::net::Membership && message.len == 2
            && !((message.data[0] | message.data[1]) & ~elec520::net::RoomMask)
            && !(message.data[0] & message.data[1])) {
            if (message.data[0] != storedMembers_) {
                Preferences settings;
                if (settings.begin("elec520") && settings.putUChar("members", message.data[0]) == 1)
                    storedMembers_ = message.data[0];
            }
            const uint8_t updated = storedMembers_ & message.data[0];
            if (updated != members_) haveBackup_ = false;
            members_ = updated;
            blocked_ = message.data[1];
            haveMembership_ = true;
            lastMembership_ = millis();
            continue;
        }
        if (message.node == elec520::net::Environment && message.kind == elec520::net::BackupCoordinator) {
            if (allowed() && (members_ & elec520::net::roomBit(message.node))
                && message.len == 1 && message.data[0] == members_) {
                haveBackup_ = true;
                lastBackup_ = millis();
            }
            continue;
        }
        if (message.node == elec520::net::Bridge && message.kind == elec520::net::HistoryAck && message.len == 12) {
            if (allowed()) history_.acknowledge(node_, readBe(message.data, 8), readBe(message.data + 8, 4));
            continue;
        }
        if (allowed() && (message.node == elec520::net::Bridge || (members_ & elec520::net::roomBit(message.node))))
            return true;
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
    return allowed() && (dst == elec520::net::Bridge || (members_ & elec520::net::roomBit(dst)))
        && link_.send(dst, kind, data, len);
}

uint16_t RoomNetwork::coordinator(uint32_t now) const {
    if (!allowed()) return 0;
    if (bridgeOnline(now)) return elec520::net::Bridge;
    if (now - started_ < 5000) return 0;
    const bool backup = node_ == elec520::net::Environment
        || (haveBackup_ && now - lastBackup_ < 5000 && link_.online(elec520::net::Environment, now));
    return backup && (members_ & elec520::net::roomBit(elec520::net::Environment)) ? elec520::net::Environment : 0;
}
