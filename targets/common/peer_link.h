#pragma once

#include <cstddef>
#include <cstdint>
#include <esp_now.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include "device_keys.h"
#include "network_record.h"

class LoRaLink;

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
    static constexpr size_t kMaxPeers = 5;
    // Called from poll(), never from the Wi-Fi receive callback.
    using DeniedJoin = void (*)(uint16_t, const uint8_t*, bool);
    DeniedJoin onDeniedJoin = nullptr;

    bool begin(uint16_t node, const uint8_t staticPmk[16],
               const elec520::keys::PeerKeyEntry* staticPeers, size_t staticPeerCount,
               uint32_t keyGeneration = elec520::keys::kKeyGeneration);
    bool poll(PeerMessage& message);
    bool send(uint16_t dst, uint8_t kind, const uint8_t* data, size_t len, bool forceLoRa = false);
    void tick(uint32_t now);

    uint64_t boot() const { return boot_; }
    uint32_t keyGeneration() const { return keyGeneration_; }
    const uint8_t* localMac() const { return localMac_; }
    bool usingNvsKeys() const { return usingNvsKeys_; }
    bool peerMac(uint16_t node, uint8_t mac[6]) const;
    bool hasPeer(uint16_t node) const;
    uint64_t peerBoot(uint16_t node) const;
    bool admissionTag(uint16_t node, const uint8_t* data, size_t len, uint8_t* tag);
    uint16_t peerForMac(const uint8_t mac[6]) const;
    bool online(uint16_t node, uint32_t now) const;
    void useFallback(LoRaLink& radio) { fallback_ = &radio; }
    bool acceptFallback(const uint8_t* data, size_t len, int rssiDbm = 0, float snrDb = 0.0f);

    void setEspNowPaused(bool paused);
    bool espNowPaused() const { return espNowPaused_; }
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
    static void receive(const esp_now_recv_info_t*, const uint8_t*, int);
    Peer* find(uint16_t node);

    Peer peers_[kMaxPeers]{};
    QueueHandle_t queue_ = nullptr;
    uint16_t node_ = 0;
    uint32_t keyGeneration_ = 0;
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

bool roomHmac(const uint8_t key[32], const uint8_t* data, size_t size, uint8_t out[32]);
bool equalTag(const uint8_t* left, const uint8_t* right, size_t size);
