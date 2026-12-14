// Keep key handling and trust decisions at the security boundary. Bench margin note from dillen.
#pragma once
// M05 - security (Simple8 Per-Device + Gatekeeper KeyBank):
//   - Each room ESP32 has a unique 8-bit key (DeviceKey8, 0x01..0xFF) + 6-byte Wi-Fi STA MAC.
//   - Gatekeeper / Arduino keeps a KeyBank of allowed (NodeId, DeviceKey8, MacAddr) tuples.
//   - Unverified ESP32s are blocked until JOIN_REQ (0x94) passes KeyBank::verify() -> JOIN_RESP(ALLOW) (0x95).
//   - Data frames (1..12) run identically over ESP-NOW and LoRa (8-bit XOR + CRC-16/CCITT-FALSE).
//
// shortcut: 8-bit XOR + CRC-16 for coursework demo; upgrade to AEAD (e.g. AES-GCM/ChaCha20) for real deployment.
#include "home/contract_v1_types.hpp"
#include "home/hal.hpp"

namespace home::m05 {

using DeviceKey8 = std::uint8_t;
using MacAddr = std::array<std::uint8_t, 6>;
using Fingerprint = std::array<std::uint8_t, 32>;

constexpr std::uint8_t kProtocolVersion = 1;
constexpr std::size_t kHeaderSize = 12, kTagSize = 2, kOverhead = kHeaderSize + kTagSize;  // 14
constexpr std::size_t kMaxPlaintext = kPayloadMax;                                         // 148
constexpr std::size_t kMaxDataFrame = kOverhead + kMaxPlaintext;                           // 162
constexpr std::size_t kMaxKeyBankEntries = 16;

constexpr std::uint16_t kFlagExpectsAck = 0x0001;
constexpr std::uint16_t kFlagRecoveryProbe = 0x0002;
constexpr std::uint16_t kFlagRouterAck = 0x0004;
constexpr std::uint16_t kFlagReplayHistory = 0x0008;
constexpr std::uint16_t kValidFlagsMask = 0x000F;

constexpr std::size_t kJoinReqSize = 19;   // ver(1)|0x94|flags(2)|src(2)|dst(2)|key8(1)|mac(6)|seq(2)|crc16(2)
constexpr std::size_t kJoinRespSize = 13;  // ver(1)|0x95|flags(2)|src(2)|dst(2)|decision(1)|seq(2)|crc16(2)
constexpr std::uint8_t kJoinDecisionBlock = 0;
constexpr std::uint8_t kJoinDecisionAllow = 1;

// ---- Shared Simple8 v1 primitives (identical across ESP-IDF, Arduino, Python) ----------------
inline std::uint16_t crc16Step(std::uint16_t crc, std::uint8_t byte) {
    crc ^= std::uint16_t(byte) << 8;
    for (int bit = 0; bit < 8; ++bit) {
        crc = (crc & 0x8000u) ? std::uint16_t((crc << 1) ^ 0x1021u) : std::uint16_t(crc << 1);
    }
    return crc;
}

inline std::uint16_t crc16Ccitt(DeviceKey8 key, ByteSpan body) {
    std::uint16_t crc = crc16Step(0xFFFFu, key);
    for (std::size_t i = 0; i < body.size; ++i) crc = crc16Step(crc, body.data[i]);
    return crc;
}

inline std::uint8_t keystreamByte(DeviceKey8 key, std::uint16_t seq, std::size_t idx) {
    return std::uint8_t(key ^ std::uint8_t((seq >> 8) & 0xFFu) ^ std::uint8_t(seq & 0xFFu) ^
                        std::uint8_t(idx & 0xFFu));
}

inline void xor8Transform(DeviceKey8 key, std::uint16_t seq, ByteSpan in, std::uint8_t* out) {
    for (std::size_t i = 0; i < in.size; ++i) {
        out[i] = std::uint8_t(in.data[i] ^ keystreamByte(key, seq, i));
    }
}

inline bool validUnicastMac(const MacAddr& mac) {
    std::uint8_t any = 0;
    for (auto b : mac) any = std::uint8_t(any | b);
    return any != 0 && (mac[0] & 1u) == 0;
}

// ---- Arduino / Gatekeeper Key Bank ----------------------------------------------------------
struct KeyBankEntry {
    NodeId node = 0;
    DeviceKey8 key = 0;
    MacAddr mac{};
    bool allowed = false;
};

class KeyBank {
public:
    Status add(NodeId node, DeviceKey8 key, const MacAddr& mac, bool allowed = true);
    bool verify(NodeId node, DeviceKey8 key, const MacAddr& mac) const;
    Status setAllowed(NodeId node, bool allowed);
    Status block(NodeId node) { return setAllowed(node, false); }
    Status allow(NodeId node) { return setAllowed(node, true); }
    bool find(NodeId node, KeyBankEntry& out) const;
    std::size_t count() const { return count_; }
    void clear() { entries_ = {}; count_ = 0; }

private:
    std::array<KeyBankEntry, kMaxKeyBankEntries> entries_{};
    std::size_t count_ = 0;
};

struct PeerKeyRecord {
    NodeId peer = 0;
    DeviceKey8 key = 0;  // unique 8-bit key for this peer (0 on joining node -> uses localKey)
    MacAddr mac{};
    bool verified = false;  // stays blocked until KeyBank approves JOIN_REQ
};

struct KeyStore {
    NodeId local = 0;
    BootId boot = 0;
    DeviceKey8 localKey = 0;  // this device's unique 8-bit key (0x01..0xFF); 0 rejected
    MacAddr localMac{};       // this device's Wi-Fi STA MAC (sent in JOIN_REQ)
    bool isGatekeeper = false;
    std::array<PeerKeyRecord, kPeersMax> peers{};
    std::size_t peerCount = 0;
};

enum class RejectReason : std::uint8_t {
    None, Malformed, UnknownPeer, WrongDestination, NoSession, BadFlags, AuthFailure,
    Replay, CounterExhausted, PayloadTooLarge, JoinBlocked
};

struct SecurityDiagnostics {
    std::uint32_t sealedFrames = 0, openedFrames = 0, authFailures = 0, replayRejected = 0,
                  malformedFrames = 0, counterExhausted = 0, joinsApproved = 0, joinsBlocked = 0;
    RejectReason lastReject = RejectReason::None;
};

struct VerifiedMessage {
    NodeId source = 0, destination = 0;
    MessageType type = MessageType::HEARTBEAT;
    std::uint16_t flags = 0;
    std::uint64_t sessionId = 0, sequence = 0;
    std::array<std::uint8_t, kMaxPlaintext> plaintext{};
    std::size_t size = 0;
    AuthContext auth{};
};

enum class FrameClass : std::uint8_t { Data, JoinControl };

struct FrameInfo {
    FrameClass cls = FrameClass::Data;
    MessageType type = MessageType::HEARTBEAT;
    MessageId id = 0;
    MessageId acknowledgementFor = 0;
    bool expectsAcknowledgement = false, recoveryProbe = false, securityControl = false;
    NodeId source = 0, destination = 0;
};

class SecuritySessionManager {
public:
    Status begin(const KeyStore& keys, std::uint16_t maxSequence = 0xFFFEu);
    bool productionReady() const { return begun_; }
    void wipe();

    // ---- gatekeeper / key-bank join handshake (0x94 / 0x95) ---------------------------------
    Status buildJoinRequest(NodeId gatekeeper, Frame& out);
    Status consumeJoinResponse(NodeId gatekeeper, ByteSpan frame, bool& outAllowed);
    Status handleJoinRequest(const KeyBank& bank, ByteSpan reqFrame, Frame& outResp, bool& outAllowed,
                             NodeId& outNode);
    void blockPeer(NodeId peer);

    // ---- data plane -------------------------------------------------------------------------
    Status seal(NodeId endpoint, MessageType type, std::uint16_t flags, ByteSpan plaintext, Frame& out);
    Status open(NodeId expectedPeer, ByteSpan frame, VerifiedMessage& out);
    Status inspect(NodeId expectedPeer, ByteSpan frame, bool outbound, FrameInfo& out);
    Status parseUntrustedSourceHint(ByteSpan frame, NodeId& source) const;
    static MessageId messageIdFor(NodeId src, NodeId dst, std::uint16_t sequence);

    // ---- session state ----------------------------------------------------------------------
    bool ready(NodeId peer) const;
    bool peerKeyFingerprint(NodeId peer, Fingerprint& out) const;
    bool authorise(const AuthContext& ctx, ResourceId resource, Action action) const;
    void invalidateSession(NodeId peer);
    void invalidateAllSessions();
    SecurityDiagnostics diagnostics() const { return diag_; }
    NodeId local() const { return keys_.local; }
    BootId boot() const { return keys_.boot; }
    DeviceKey8 localKey() const { return keys_.localKey; }
    const MacAddr& localMac() const { return keys_.localMac; }
    void setMaxSequenceForTest(std::uint16_t v) { maxSequence_ = v; }
    bool sessionInfo(NodeId peer, std::uint64_t& sessionId, std::uint64_t& txSeq, std::uint64_t& rxMax) const;

private:
    struct Session {
        bool active = false;
        std::uint64_t id = 0, rxMax = 0, rxMask = 0;
        std::uint16_t txSeq = 0;
    };
    struct Peer {
        NodeId id = 0;
        DeviceKey8 key = 0;
        MacAddr mac{};
        Session session{};
    };

    Peer* find(NodeId);
    const Peer* find(NodeId) const;
    void reject(RejectReason, std::uint32_t SecurityDiagnostics::*counter = nullptr);
    bool replayOk(const Session&, std::uint16_t seq) const;
    void replayCommit(Session&, std::uint16_t seq);
    Status decryptData(const Peer&, const Session&, ByteSpan frame, VerifiedMessage& out, bool outboundOwn);

    bool begun_ = false;
    KeyStore keys_{};
    std::uint16_t maxSequence_ = 0xFFFEu;
    std::array<Peer, kPeersMax> peers_{};
    SecurityDiagnostics diag_{};
    std::uint16_t joinSeq_ = 0;
};

}  // namespace home::m05
