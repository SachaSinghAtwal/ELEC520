#pragma once

#include "lora_link.h"
#include "network_record.h"
#include "peer_link.h"
#include "room_history.h"

class RoomNetwork {
public:
    void begin(uint16_t node, std::initializer_list<uint8_t> reservedPins,
               std::initializer_list<uint8_t> defaultLoRaPins, bool enableDefaultLoRa);
    void tick(uint32_t now);
    bool poll(PeerMessage& message);
    bool send(uint16_t dst, uint8_t kind, const uint8_t* data, size_t len);
    bool sendPeer(uint16_t dst, uint8_t kind, const uint8_t* data, size_t len, bool forceLoRa = false);

    void setDirectPeer(uint16_t peerNode) { directPeer_ = peerNode; }
    void setAdmissionPaused(bool paused) { admissionPaused_ = paused; }
    bool admissionPaused() const { return admissionPaused_; }
    void setEspNowPaused(bool paused) { link_.setEspNowPaused(paused); }

    elec520::RoomHistory& history() { return history_; }
    void flushHistory(uint32_t now);
    uint64_t boot() const { return link_.boot(); }
    bool bridgeOnline(uint32_t now) const {
        return allowed() && haveMembership_ && now - lastMembership_ < 5000 &&
               link_.online(elec520::net::Bridge, now);
    }
    uint16_t coordinator(uint32_t now) const;

    bool ready() const { return ready_; }
    bool admitted() const { return active_; }
    bool allowed() const { return active_ && (members_ & elec520::net::roomBit(node_)); }
    bool provisioned() const { return provisioned_; }
    bool usingNvsJoinKey() const { return usingNvsJoinKey_; }
    uint8_t members() const { return members_; }
    PeerLink& link() { return link_; }
    const PeerLink& link() const { return link_; }
    LoRaLink& radio() { return radio_; }
    const LoRaLink& radio() const { return radio_; }

private:
    bool needsAdmission() const {
        return !(blocked_ & elec520::net::roomBit(node_)) &&
               (!active_ || (haveMembership_ && !allowed()));
    }
    void input(const uint8_t* data, size_t len, uint32_t now);
    bool sendAdmissionFrame(uint32_t now, bool preferEspNow);
    bool tag(uint8_t purpose, const uint8_t* transcript, uint8_t out[32]);

    PeerLink link_;
    LoRaLink radio_;
    elec520::RoomHistory history_;
    uint8_t mac_[6]{};
    uint8_t secret_[32]{};
    uint8_t request_[18]{};
    uint8_t proof_[79]{};
    uint16_t node_ = 0;
    uint16_t directPeer_ = 0;
    uint8_t members_ = 0;
    uint8_t storedMembers_ = 0;
    uint8_t blocked_ = 0;
    uint32_t lastMembership_ = 0;
    uint32_t lastHistory_ = 0;
    uint32_t lastBackup_ = 0;
    uint16_t lastCoordinator_ = 0;
    uint32_t started_ = 0;
    uint32_t lastAdmission_ = 0;
    bool active_ = false;
    bool ready_ = false;
    bool provisioned_ = false;
    bool usingNvsJoinKey_ = false;
    bool admissionPaused_ = false;
    bool haveChallenge_ = false;
    bool haveMembership_ = false;
    bool haveBackup_ = false;
};
