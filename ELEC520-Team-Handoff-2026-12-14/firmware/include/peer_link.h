// Define how room peers exchange messages and track a live connection. Bench margin note from Jamie.
#pragma once

#include <cstddef>
#include <cstdint>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <esp_now.h>
#include "network_record.h"
class LoRaLink;

struct PeerMessage {
    uint16_t node;
    uint64_t boot;
    uint32_t seq;
    uint8_t kind;
    uint8_t len;
    uint8_t data[96];
};

class PeerLink {
public:
    bool begin(uint16_t node);
    bool poll(PeerMessage& message);
    bool send(uint16_t dst, uint8_t kind, const uint8_t* data, size_t len);
    void tick(uint32_t now);
    uint64_t boot() const { return boot_; }
    bool peerMac(uint16_t node, uint8_t mac[6]) const;
    bool admissionTag(uint16_t node, const uint8_t* data, size_t len, uint8_t* tag);
    uint16_t peerForMac(const uint8_t mac[6]) const;
    bool online(uint16_t node, uint32_t now) const;
    void useFallback(LoRaLink& radio) { fallback_ = &radio; }
    bool acceptFallback(const uint8_t* data, size_t len);

private:
    struct Peer {
        uint16_t node;
        uint8_t mac[6];
        uint8_t key[32];
        uint64_t boot;
        uint32_t sequence;
        uint32_t lastSeen;
        bool current;
    };
    struct Received {
        uint8_t mac[6];
        uint8_t len;
        uint8_t bytes[139];
        bool fallback;
    };
    static PeerLink* active_;
    static void receive(const esp_now_recv_info_t*, const uint8_t*, int);
    Peer* find(uint16_t node);
    Peer peers_[3]{};
    QueueHandle_t queue_ = nullptr;
    uint16_t node_ = 0;
    uint64_t boot_ = 0;
    uint32_t sequence_ = 0;
    uint32_t announce_ = 0;
    LoRaLink* fallback_ = nullptr;
};

bool roomHmac(const uint8_t key[32], const uint8_t* data, size_t size, uint8_t out[32]);
bool equalTag(const uint8_t* left, const uint8_t* right, size_t size);
