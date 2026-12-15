// G01 - Seeed Studio XIAO ESP32-C6 Production Gateway Bridge (ID 1)
// Bridges 5 authenticated room nodes (257..261) over ESP-NOW / LoRa to H01 (UNO Q) via M15 UART.
#include <Arduino.h>
#include <Preferences.h>

#include <algorithm>
#include <cstring>

#include "config.h"
#include "device_keys.h"
#include "lora_link.h"
#include "m15_serial.h"
#include "network_record.h"
#include "peer_link.h"

static_assert(elec520::keys::kDeviceNodeId == 1);

namespace {

using home::protocol::get16;
using home::protocol::get32;
using home::protocol::put16;
using home::protocol::put32;
using home::serial::Envelope;

constexpr uint16_t kBridge = elec520::net::Bridge;
constexpr uint16_t kFirstRoom = elec520::net::FirstRoom;
constexpr size_t kRooms = elec520::net::RoomCount;
constexpr uint32_t kStatusPeriodMs = 2000;
constexpr uint32_t kScanPeriodMs = 3000;
constexpr uint32_t kAdmissionWindowMs = 42000;
constexpr uint32_t kRelayIntervalMs = 500;
constexpr size_t kMacSize = 6;
constexpr size_t kTranscriptSize = 40;
constexpr size_t kAdmissionRecordSize = 73;
constexpr size_t kTagSize = 32;
constexpr char kFirmware[] = "G01 final-5n-window";
constexpr char kDeniedDomain[] = "ELEC520 bridge denied v1";
constexpr char kAdmissionDomain[] = "ELEC520 bridge admission v1";
constexpr char kPolicyDomain[] = "ELEC520 bridge policy v1";
constexpr char kStorageDomain[] = "ELEC520 bridge storage v1";
constexpr char kTelemetryDomain[] = "ELEC520 bridge telemetry v1";
constexpr char kHistoryDomain[] = "ELEC520 bridge history v1";
constexpr char kStatusDomain[] = "ELEC520 bridge status v1";
constexpr char kCommandDomain[] = "ELEC520 bridge command v1";
constexpr char kResultDomain[] = "ELEC520 bridge result v1";
constexpr char kScanDomain[] = "ELEC520 bridge scan v1";

enum : uint8_t {
    Hello = 0x20,
    Status = 0x21,
    CommandResult = 0x34,
    AdmissionIn = 0x37,
    Telemetry = 0x38,
    History = 0x39,
    VerifiedStatus = 0x3a,
    VerifiedResult = 0x3b,
    DeniedJoin = 0x3c,
    Command = 0xa1,
    AdmissionOut = 0xa3,
    StorageAck = 0xa4,
    Policy = 0xa5,
    VerifiedCommand = 0xa6,
    ScanReq = 0xa7,
};

enum : uint8_t { AdmissionHello = 1, Challenge = 2, Proof = 3, Grant = 4 };

struct Admission {
    uint64_t boot = 0;
    uint64_t request = 0;
    uint32_t started = 0;
    uint32_t lastRelay = 0;
    bool hasChallenge = false;
    bool forwardedProof = false;
    bool granted = false;
    bool replyPending = false;
    bool viaEspNow = false;
    uint8_t transcript[kTranscriptSize]{};
    uint8_t reply[kMacSize + kAdmissionRecordSize]{};
};

struct Device {
    bool paired = false;
    bool admitted = false;
    uint8_t mac[kMacSize]{};
    uint64_t stateBoot = 0;
    uint32_t stateUptime = 0;
    uint32_t stateReceived = 0;
    uint32_t commandDeadline = 0;
    uint64_t commandBoot = 0;
    uint8_t commandId[16]{};
    bool commandPending = false;
    Admission pending;
};

HardwareSerial unoq(g01::config::kUartNumber);
PeerLink primary;
LoRaLink fallback;
Preferences trust;
home::serial::Parser parser;
home::Queue<Envelope, 8> outgoing;
home::Queue<Envelope, 4> archived;
std::array<uint8_t, home::serial::kEncoded> txFrame{};
size_t txSize = 0;
size_t txPosition = 0;
Device devices[kRooms];
uint8_t hostKey[kTagSize]{};
bool networkReady = false;
bool loraReady = false;
bool trustReady = false;
bool hostKeyReady = false;
bool havePolicy = false;
uint16_t blockedMask = 0;
uint32_t policyRevision = 0;
uint32_t lastStatus = 0;
uint32_t lastMembership = 0;
uint32_t lastScan = 0;
uint32_t txSequence = 0;
uint32_t radioReceived = 0;
uint32_t accepted = 0;
uint32_t rejected = 0;
uint32_t admissionRelayed = 0;
uint32_t dropped = 0;

Device* deviceFor(uint16_t node) {
    if (node < kFirstRoom || node >= kFirstRoom + kRooms) return nullptr;
    Device& device = devices[node - kFirstRoom];
    return device.paired ? &device : nullptr;
}

bool isBlocked(uint16_t node) {
    return node >= kFirstRoom && node < kFirstRoom + kRooms &&
           (blockedMask & (uint16_t{1} << (node - kFirstRoom))) != 0;
}

bool makeTag(const char* domain, const uint8_t* data, size_t length, uint8_t* tag) {
    uint8_t input[40 + home::serial::kPayload];
    const size_t domainLength = std::strlen(domain) + 1;
    if (!hostKeyReady || domainLength > 40 || length > home::serial::kPayload) return false;
    std::memcpy(input, domain, domainLength);
    std::memcpy(input + domainLength, data, length);
    return roomHmac(hostKey, input, domainLength + length, tag);
}

bool authentic(const Envelope& message, const char* domain, size_t length) {
    uint8_t tag[kTagSize];
    return message.size == length + sizeof(tag) &&
           makeTag(domain, message.payload.data(), length, tag) &&
           equalTag(tag, message.payload.data() + length, sizeof(tag));
}

bool queueOutput(Envelope& message, const char* domain = nullptr, bool history = false) {
    if (domain) {
        if (message.size > home::serial::kPayload - kTagSize ||
            !makeTag(domain, message.payload.data(), message.size,
                     message.payload.data() + message.size)) {
            ++dropped;
            return false;
        }
        message.size += kTagSize;
    }
    const bool queued = history ? archived.push(message) : outgoing.push(message);
    if (!queued) ++dropped;
    return queued;
}

// Only the gateway observation is authenticated. A sender's ID and MAC are claims.
// Limit repeat reports and total UART traffic independently of the peer table.
void reportDeniedJoin(uint16_t node, const uint8_t* mac, bool espNow) {
    struct Seen { uint16_t id; uint8_t mac[6]; uint32_t at; };
    static Seen recent[16]{};
    static size_t slot = 0;
    static uint32_t serial = 0, interval = 0;
    static unsigned count = 0;
    const uint32_t now = millis();
    if (!hostKeyReady || !networkReady || !node || node == kBridge || (mac[0] & 1) ||
        !std::any_of(mac, mac + 6, [](uint8_t b) { return b != 0; })) return;
    if (now - interval >= 1000) { interval = now; count = 0; }
    if (count >= 4) return;
    for (const auto& entry : recent) {
        if (entry.id == node && !std::memcmp(entry.mac, mac, 6) && now - entry.at < 10000) return;
    }
    Envelope message{};
    message.type = DeniedJoin;
    auto* p = message.payload.data();
    writeBe(p, 8, primary.boot());
    put32(p + 8, ++serial);
    put16(p + 12, node);
    std::memcpy(p + 14, mac, 6);
    p[20] = espNow ? 1 : 2;
    message.size = 21;
    if (!queueOutput(message, kDeniedDomain)) return;
    auto& entry = recent[slot++ % 16];
    entry.id = node;
    entry.at = now;
    std::memcpy(entry.mac, mac, 6);
    ++count;
}

void uartTransmit() {
    if (txPosition == txSize) {
        Envelope next;
        if (!outgoing.pop(next) && !archived.pop(next)) return;
        next.sequence = txSequence++;
        txPosition = 0;
        if (home::serial::encode(next, txFrame, txSize) != home::Status::Ok) {
            txSize = 0;
            ++dropped;
            return;
        }
    }
    const int freeBytes = unoq.availableForWrite();
    if (freeBytes > 0) {
        const size_t count = std::min(txSize - txPosition, static_cast<size_t>(freeBytes));
        txPosition += unoq.write(txFrame.data() + txPosition, count);
    }
}

void sendStatus(uint32_t now) {
    Envelope message;
    message.type = hostKeyReady ? VerifiedStatus : Status;
    auto* data = message.payload.data();
    put32(data, now);
    writeBe(data + 4, 8, primary.boot());
    data[12] = (networkReady && hostKeyReady && havePolicy) ? 1 : 0;
    put32(data + 13, radioReceived);
    put32(data + 17, accepted);
    put32(data + 21, rejected);
    put32(data + 25, admissionRelayed);
    put32(data + 29, dropped);
    put32(data + 33, static_cast<uint32_t>(parser.errors));
    data[37] = sizeof(kFirmware) - 1;
    std::memcpy(data + 38, kFirmware, sizeof(kFirmware) - 1);
    message.size = 37 + sizeof(kFirmware);
    queueOutput(message, hostKeyReady ? kStatusDomain : nullptr);
}

void sendHello() {
    Envelope message;
    message.type = Hello;
    writeBe(message.payload.data(), 8, primary.boot());
    message.payload[8] = sizeof(kFirmware) - 1;
    std::memcpy(message.payload.data() + 9, kFirmware, sizeof(kFirmware) - 1);
    message.size = 8 + sizeof(kFirmware);
    queueOutput(message);
}

bool remember(uint16_t node, Device& device) {
    if (device.admitted) return true;
    char key[] = "peer0";
    key[4] += static_cast<char>(node - kFirstRoom);
    if (trust.putBytes(key, device.mac, sizeof(device.mac)) != sizeof(device.mac)) return false;
    device.admitted = true;
    return true;
}

uint8_t currentMembersMask() {
    uint8_t members = 0;
    for (size_t i = 0; i < kRooms; ++i) {
        const uint16_t node = kFirstRoom + i;
        if (devices[i].admitted && !isBlocked(node)) {
            members |= elec520::net::roomBit(node);
        }
    }
    return members;
}

void scanPeers(uint32_t now) {
    if (!networkReady || !havePolicy || !hostKeyReady) return;
    for (size_t i = 0; i < kRooms; ++i) {
        const uint16_t node = kFirstRoom + i;
        if (!devices[i].paired || isBlocked(node)) continue;
        primary.send(node, elec520::net::BootAnnounce, nullptr, 0);
        primary.send(node, elec520::net::Heartbeat, nullptr, 0);
        if (!devices[i].admitted || !primary.online(node, now)) {
            primary.send(node, elec520::net::ScanProbe, nullptr, 0);
        }
    }
}

void applyPolicy(const Envelope& message, uint32_t now) {
    if (message.size < 5 + kTagSize) return;
    const auto* data = message.payload.data();
    const size_t count = data[4];
    if (count > 64 || !authentic(message, kPolicyDomain, 5 + 2 * count)) return;
    const uint32_t revision = get32(data);
    uint16_t mask = 0;
    for (size_t i = 0; i < count; ++i) {
        const uint16_t node = get16(data + 5 + i * 2);
        if (node >= kFirstRoom && node < kFirstRoom + kRooms) {
            mask |= uint16_t{1} << (node - kFirstRoom);
        }
    }
    if (havePolicy && revision < policyRevision) return;
    if (havePolicy && revision == policyRevision && mask == blockedMask) return;
    uint8_t saved[6];
    put32(saved, revision);
    put16(saved + 4, mask);
    if (!trustReady || trust.putBytes("policy", saved, sizeof(saved)) != sizeof(saved)) return;
    const bool firstPolicy = !havePolicy;
    havePolicy = true;
    policyRevision = revision;
    blockedMask = mask;
    for (size_t i = 0; i < kRooms; ++i) {
        if (isBlocked(kFirstRoom + i)) devices[i].pending = {};
    }
    if (firstPolicy) {
        scanPeers(now);
        lastScan = now;
    }
}

void admissionFromHost(const Envelope& message, uint32_t now) {
    constexpr size_t kReplySize = kMacSize + kAdmissionRecordSize;
    if (!havePolicy || !authentic(message, kAdmissionDomain, kReplySize)) return;
    const uint8_t* data = message.payload.data();
    const uint8_t opcode = data[kMacSize];
    const uint8_t* transcript = data + kMacSize + 1;
    const uint16_t node = get16(transcript);
    Device* device = deviceFor(node);
    if (!device || isBlocked(node) || std::memcmp(data, device->mac, kMacSize) != 0 ||
        std::memcmp(transcript + 2, device->mac, kMacSize) != 0) {
        return;
    }
    Admission& pending = device->pending;
    if (!pending.request || now - pending.started >= kAdmissionWindowMs ||
        readBe(transcript + 8, 8) != pending.boot ||
        readBe(transcript + 16, 8) != pending.request) {
        return;
    }
    if (opcode == Challenge) {
        if (pending.granted) return;
        if (pending.forwardedProof &&
            std::memcmp(pending.transcript, transcript, kTranscriptSize) != 0) {
            return;
        }
        std::memcpy(pending.transcript, transcript, kTranscriptSize);
        pending.hasChallenge = true;
        pending.lastRelay = now - kRelayIntervalMs;
    } else if (opcode == Grant) {
        if (!pending.forwardedProof ||
            std::memcmp(pending.transcript, transcript, kTranscriptSize) != 0 ||
            !remember(node, *device)) {
            return;
        }
        pending.granted = true;
    } else {
        return;
    }
    std::memcpy(pending.reply, data, kReplySize);
    const bool sentEsp =
        networkReady && primary.send(node, elec520::net::AdmissionDown, pending.reply, kReplySize);
    if (opcode == Grant && networkReady) {
        const uint8_t membership[] = {currentMembersMask(), static_cast<uint8_t>(blockedMask)};
        primary.send(node, elec520::net::Membership, membership, sizeof(membership));
    }
    pending.replyPending = loraReady && (!sentEsp || !pending.viaEspNow || !primary.online(node, now));
}

bool handleAdmissionUp(const uint8_t* data, size_t length, uint32_t now, bool viaEspNow) {
    constexpr size_t kHelloSize = kMacSize + 19;
    constexpr size_t kProofSize = kMacSize + kAdmissionRecordSize;
    if (length != kHelloSize && length != kProofSize) return false;
    const uint8_t* record = data + kMacSize;
    const uint16_t node = get16(record + 1);
    const bool hello = length == kHelloSize && record[0] == AdmissionHello;
    const bool proof = length == kProofSize && record[0] == Proof;
    Device* device = deviceFor(node);
    if ((!hello && !proof) || !hostKeyReady || !havePolicy || !device || isBlocked(node) ||
        std::memcmp(device->mac, data, kMacSize) != 0) {
        if ((hello || proof) && (!device || std::memcmp(device->mac, data, kMacSize)))
            reportDeniedJoin(node, data, viaEspNow);
        ++rejected;
        return false;
    }
    Admission& pending = device->pending;
    if (hello) {
        const uint64_t boot = readBe(record + 3, 8);
        const uint64_t request = readBe(record + 11, 8);
        if (!boot || !request) return false;
        if (!pending.request || now - pending.started >= kAdmissionWindowMs) {
            pending = {};
            pending.boot = boot;
            pending.request = request;
            pending.started = now;
            pending.lastRelay = now - kRelayIntervalMs;
            pending.viaEspNow = viaEspNow;
        } else if (pending.boot != boot || pending.request != request) {
            return false;
        }
    } else if (!pending.hasChallenge || now - pending.started >= kAdmissionWindowMs ||
               std::memcmp(record + 1, pending.transcript, kTranscriptSize) != 0) {
        return false;
    }
    pending.viaEspNow = viaEspNow;
    if (now - pending.lastRelay < kRelayIntervalMs) return false;
    pending.lastRelay = now;
    if (proof && pending.granted) {
        const bool sentEsp =
            viaEspNow && networkReady &&
            primary.send(node, elec520::net::AdmissionDown, pending.reply, sizeof(pending.reply));
        if (sentEsp) {
            const uint8_t membership[] = {currentMembersMask(), static_cast<uint8_t>(blockedMask)};
            primary.send(node, elec520::net::Membership, membership, sizeof(membership));
        }
        pending.replyPending = loraReady && (!sentEsp || !viaEspNow);
        return true;
    }
    Envelope message;
    message.type = AdmissionIn;
    message.size = length;
    std::copy_n(data, length, message.payload.begin());
    if (queueOutput(message, kAdmissionDomain)) {
        ++admissionRelayed;
        if (proof) pending.forwardedProof = true;
        return true;
    }
    return false;
}

void radioAdmission(uint32_t now) {
    constexpr size_t kHelloSize = kMacSize + 19;
    constexpr size_t kProofSize = kMacSize + kAdmissionRecordSize;
    uint8_t data[146];
    size_t length = sizeof(data);
    int rssi = 0;
    float snr = 0.0f;
    if (!loraReady || !fallback.poll(data, length, rssi, snr)) return;
    if (length && data[0] == 0xf1) {
        if (networkReady) primary.acceptFallback(data, length, rssi, snr);
        return;
    }
    ++radioReceived;
    constexpr size_t kRadioTag = elec520::net::AdmissionTagSize;
    if (length != kHelloSize + kRadioTag && length != kProofSize + kRadioTag) return;
    length -= kRadioTag;

    const uint8_t* record = data + kMacSize;
    const uint16_t node = get16(record + 1);
    const Device* device = deviceFor(node);
    uint8_t expected[kRadioTag];
    if (!device || !primary.admissionTag(node, data, length, expected) ||
        !equalTag(expected, data + length, kRadioTag)) {
        if ((length == kHelloSize && record[0] == AdmissionHello) ||
            (length == kProofSize && record[0] == Proof))
            reportDeniedJoin(node, data, false);
        ++rejected;
        return;
    }
    (void)handleAdmissionUp(data, length, now, false);
}

void sendAdmissionReply(uint32_t now) {
    static size_t next = 0;
    for (size_t i = 0; i < kRooms; ++i) {
        const size_t index = (next + i) % kRooms;
        auto& pending = devices[index].pending;
        if (!pending.replyPending) continue;
        if (now - pending.started >= kAdmissionWindowMs) {
            pending = {};
            continue;
        }
        if (fallback.send(pending.reply, sizeof(pending.reply))) {
            pending.replyPending = false;
            next = (index + 1) % kRooms;
        }
        return;
    }
}

bool liveDeadline(uint32_t deadline, uint32_t now) {
    const uint32_t remaining = deadline - now;
    return remaining > 0 && remaining <= elec520::net::MaxCommandTtl;
}

bool sendVerifiedResult(uint16_t node, uint64_t boot, const uint8_t* result) {
    Envelope reply;
    reply.type = VerifiedResult;
    reply.size = 10 + elec520::net::ResultSize;
    put16(reply.payload.data(), node);
    writeBe(reply.payload.data() + 2, 8, boot);
    std::copy_n(result, elec520::net::ResultSize, reply.payload.begin() + 10);
    return queueOutput(reply, kResultDomain);
}

void forwardCommand(const Envelope& message, uint32_t now) {
    using namespace elec520::net;
    if (!havePolicy || !authentic(message, kCommandDomain, CommandSize + 12)) return;
    const auto* data = message.payload.data();
    if (readBe(data + CommandSize, 8) != primary.boot()) return;
    const uint16_t node = get16(data + 16);
    const uint64_t ownerBoot = readBe(data + 26, 8);
    const auto deadline = get32(data + CommandSize + 8);
    const auto ttl = get32(data + 42);
    Device* device = deviceFor(node);
    Result status = Applied;
    const bool isControllableRoom = (node == 257 || node == 258);
    const auto resource = get16(data + 18);
    if (!device || !device->admitted || isBlocked(node)) {
        status = RejectedAuth;
    } else if (!isControllableRoom || (resource != 1 && resource != 2) || get16(data + 20) != 1 ||
               get32(data + 38)) {
        status = Unsupported;
    } else if (resource == 2 && (get32(data + 22) < 15 || get32(data + 22) > 75)) {
        status = Range;
    } else if (!liveDeadline(deadline, now) || deadline - now > ttl || ttl > MaxCommandTtl) {
        status = Expired;
    } else if (!ownerBoot || ownerBoot != device->stateBoot || !primary.online(node, now) ||
               now - device->stateReceived >= 3000) {
        status = Stale;
    } else if (device->commandPending && liveDeadline(device->commandDeadline, now)) {
        status = Busy;
    }
    if (status == Applied) {
        uint8_t command[CommandSize];
        std::copy_n(data, sizeof(command), command);
        put32(command + 42, device->stateUptime + (deadline - device->stateReceived));
        if (primary.send(node, LightCommand, command, sizeof(command))) {
            device->commandDeadline = deadline;
            device->commandBoot = ownerBoot;
            std::copy_n(data, sizeof(device->commandId), device->commandId);
            device->commandPending = true;
            return;
        }
        status = Busy;
    }
    if (status == Busy && device->commandPending &&
        std::memcmp(data, device->commandId, 16) == 0) {
        return;
    }
    uint8_t reply[ResultSize]{};
    std::copy_n(data, 16, reply);
    put16(reply + 16, status);
    sendVerifiedResult(node, ownerBoot, reply);
}

void receivePeer(const PeerMessage& peer, uint32_t now) {
    ++radioReceived;
    Device* device = deviceFor(peer.node);
    if (peer.kind == elec520::net::AdmissionUp) {
        if ((peer.len != kMacSize + 19 && peer.len != kMacSize + kAdmissionRecordSize) ||
            !device || isBlocked(peer.node) ||
            std::memcmp(device->mac, peer.data, kMacSize) != 0 ||
            get16(peer.data + kMacSize + 1) != peer.node) {
            ++rejected;
            return;
        }
        if (handleAdmissionUp(peer.data, peer.len, now, true)) {
            ++accepted;
        }
        return;
    }
    if (!device || !device->admitted || isBlocked(peer.node)) {
        ++rejected;
        return;
    }
    const bool isEnvNode = (peer.node == 259 || peer.node == 260 || peer.node == 261);
    const bool environment = isEnvNode && peer.kind == elec520::net::EnvironmentReading && peer.len == 9;
    const bool room = !isEnvNode && peer.kind == elec520::net::RoomState && peer.len == 15;
    const bool heartbeat = peer.kind == elec520::net::Heartbeat && peer.len == 0;
    const bool history = peer.kind == elec520::net::HistoryRecord && peer.len > 4 &&
                         peer.len <= sizeof(peer.data);
    if (peer.kind == elec520::net::LightResult && peer.len == elec520::net::ResultSize) {
        if (device->commandPending && device->commandBoot == peer.boot &&
            std::memcmp(peer.data, device->commandId, sizeof(device->commandId)) == 0 &&
            sendVerifiedResult(peer.node, peer.boot, peer.data)) {
            device->commandPending = false;
        }
        return;
    }
    if (!environment && !room && !heartbeat && !history) {
        ++rejected;
        return;
    }
    ++accepted;
    Envelope reply;
    reply.type = history ? History : Telemetry;
    uint8_t* data = reply.payload.data();
    put16(data, peer.node);
    writeBe(data + 2, 8, peer.boot);
    if (history) {
        std::memcpy(data + 10, peer.data, peer.len);
        reply.size = 10 + peer.len;
        queueOutput(reply, kHistoryDomain, true);
    } else {
        const size_t bodyLength = room ? 11 : peer.len;
        if (room) {
            device->stateBoot = peer.boot;
            device->stateUptime = get32(peer.data + bodyLength);
            device->stateReceived = now;
        }
        put32(data + 10, peer.seq);
        data[14] = peer.kind;
        std::memcpy(data + 15, peer.data, bodyLength);
        reply.size = 15 + bodyLength;
        queueOutput(reply, kTelemetryDomain);
    }
}

void processUart(const Envelope& message, uint32_t now) {
    switch (message.type) {
        case AdmissionOut:
            admissionFromHost(message, now);
            break;
        case Policy:
            applyPolicy(message, now);
            break;
        case VerifiedCommand:
            forwardCommand(message, now);
            break;
        case ScanReq:
            if (authentic(message, kScanDomain, 4)) {
                scanPeers(now);
                lastScan = now;
            }
            break;
        case StorageAck: {
            if (!authentic(message, kStorageDomain, 14)) return;
            const uint16_t node = get16(message.payload.data());
            const auto* device = deviceFor(node);
            if (device && device->admitted && !isBlocked(node)) {
                primary.send(node, elec520::net::HistoryAck, message.payload.data() + 2, 12);
            }
            break;
        }
        case Command: {
            if (message.size != 46) return;
            Envelope result;
            result.type = CommandResult;
            result.size = 27;
            std::copy_n(message.payload.begin(), 16, result.payload.begin());
            put16(result.payload.data() + 16, 10);
            queueOutput(result);
            break;
        }
        default:
            break;
    }
}

}  // namespace

void setup() {
    Serial.begin(115200);
    Serial.setTxTimeoutMs(0);
    unoq.begin(g01::config::kUartBaud, SERIAL_8N1, g01::config::kUartRx, g01::config::kUartTx);

    primary.onDeniedJoin = reportDeniedJoin;
    networkReady = primary.begin(g01::config::kLocalNodeId, elec520::keys::kNetworkPmk,
                                 elec520::keys::kPeers, elec520::keys::kPeerCount);

    using namespace g01::config;
    loraReady = fallback.begin(
        {static_cast<uint8_t>(kUartRx), static_cast<uint8_t>(kUartTx), kLoRaDio0},
        {kLoRaSck, kLoRaMiso, kLoRaMosi, kLoRaCs, kLoRaReset}, kEnableLoRa);

    trustReady = trust.begin("elec-bridge", false);
    if (trustReady) {
        const bool keyRotated = trust.getUInt("keyGen", 0) != elec520::keys::kKeyGeneration;
        if (keyRotated) {
            trust.remove("policy");
            trust.remove("host-key");
            for (size_t i = 0; i < kRooms; ++i) {
                char key[] = "peer0";
                key[4] += static_cast<char>(i);
                trust.remove(key);
            }
            if (std::any_of(std::begin(elec520::keys::kBridgeHostKey),
                            std::end(elec520::keys::kBridgeHostKey),
                            [](uint8_t b) { return b != 0; })) {
                std::memcpy(hostKey, elec520::keys::kBridgeHostKey, sizeof(hostKey));
                trust.putBytes("host-key", hostKey, sizeof(hostKey));
                hostKeyReady = true;
            }
            trust.putUInt("keyGen", elec520::keys::kKeyGeneration);
        } else {
            if (trust.getBytesLength("host-key") == sizeof(hostKey) &&
                trust.getBytes("host-key", hostKey, sizeof(hostKey)) == sizeof(hostKey) &&
                std::any_of(std::begin(hostKey), std::end(hostKey), [](uint8_t b) { return b != 0; })) {
                hostKeyReady = true;
            } else if (std::any_of(std::begin(elec520::keys::kBridgeHostKey),
                                   std::end(elec520::keys::kBridgeHostKey),
                                   [](uint8_t b) { return b != 0; })) {
                std::memcpy(hostKey, elec520::keys::kBridgeHostKey, sizeof(hostKey));
                trust.putBytes("host-key", hostKey, sizeof(hostKey));
                hostKeyReady = true;
            }
            uint8_t saved[6];
            havePolicy = trust.getBytes("policy", saved, sizeof(saved)) == sizeof(saved);
            if (havePolicy) {
                policyRevision = get32(saved);
                blockedMask = get16(saved + 4);
            }
        }
    }

    for (size_t i = 0; i < kRooms; ++i) {
        auto& device = devices[i];
        device.paired = networkReady && primary.peerMac(kFirstRoom + i, device.mac);
        if (trustReady && hostKeyReady && device.paired) {
            char key[] = "peer0";
            key[4] += static_cast<char>(i);
            uint8_t stored[kMacSize];
            device.admitted = trust.getBytes(key, stored, sizeof(stored)) == sizeof(stored) &&
                              std::memcmp(stored, device.mac, sizeof(stored)) == 0;
        }
    }

    sendHello();
    Serial.printf("[BOOT] node=G01 id=%u boot=%llu key_gen=%08lx espnow_ready=%d lora_ready=%d lora_ver=%02x host_key_ready=%d\n",
                  unsigned(kBridge), static_cast<unsigned long long>(primary.boot()),
                  static_cast<unsigned long>(primary.keyGeneration()),
                  networkReady, loraReady, unsigned(fallback.version()), hostKeyReady);
}

void loop() {
    const uint32_t now = millis();
    for (unsigned i = 0; i < home::serial::kEncoded && unoq.available(); ++i) {
        const int byte = unoq.read();
        if (byte < 0) break;
        parser.feed(static_cast<uint8_t>(byte));
        if (byte == 0) {
            Envelope received;
            if (parser.poll(received)) processUart(received, now);
        }
    }
    if (networkReady) {
        primary.tick(now);
        PeerMessage message;
        for (unsigned i = 0; i < 6 && primary.poll(message); ++i) {
            receivePeer(message, now);
        }
        if (havePolicy && hostKeyReady && now - lastMembership >= 1000) {
            lastMembership = now;
            const uint8_t membership[] = {currentMembersMask(), static_cast<uint8_t>(blockedMask)};
            for (size_t i = 0; i < kRooms; ++i) {
                if (devices[i].paired) {
                    primary.send(kFirstRoom + i, elec520::net::Membership,
                                 membership, sizeof(membership));
                }
            }
        }
        if (havePolicy && hostKeyReady && now - lastScan >= kScanPeriodMs) {
            lastScan = now;
            bool needScan = false;
            for (size_t i = 0; i < kRooms; ++i) {
                const uint16_t node = kFirstRoom + i;
                if (devices[i].paired && !isBlocked(node) &&
                    (!devices[i].admitted || !primary.online(node, now))) {
                    needScan = true;
                    break;
                }
            }
            if (needScan) scanPeers(now);
        }
    }
    if (loraReady) {
        fallback.tick();
        radioAdmission(now);
        sendAdmissionReply(now);
    }
    if (now - lastStatus >= kStatusPeriodMs) {
        lastStatus = now;
        sendStatus(now);
    }
    uartTransmit();
    delay(1);
}
