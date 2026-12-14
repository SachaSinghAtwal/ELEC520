// Keep key handling and trust decisions at the security boundary. Bench margin note from Sacha.
#include "home/security.hpp"
#include "home/crypto_adapter.hpp"
#include <cstring>

namespace home::m05 {
namespace {

std::uint32_t fnv1aNonZero(const std::uint8_t* p, std::size_t n) {
    std::uint32_t h = 2166136261u;
    for (std::size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 16777619u; }
    return h ? h : 1u;
}

bool validNodeId(NodeId n) { return n != ids::kReserved0 && n != ids::kReservedFFFF; }
bool validMessageType(std::uint8_t t) { return t >= kMessageTypeMin && t <= kMessageTypeMax; }

std::uint64_t makeSessionId(BootId boot, NodeId peer) {
    const std::uint64_t id = (std::uint64_t(boot) << 16) | std::uint64_t(peer);
    return id ? id : 1ull;
}

bool validateDataHeader(const std::uint8_t* b, std::size_t len, NodeId& src, NodeId& dst,
                        MessageType& type, std::uint16_t& flags, std::uint16_t& seq,
                        std::uint16_t& ctLen) {
    if (len < kOverhead || len > kMaxDataFrame) return false;
    if (b[0] != kProtocolVersion || !validMessageType(b[1])) return false;
    flags = wire::get16(b + 2);
    if ((flags & ~kValidFlagsMask) != 0) return false;
    src = wire::get16(b + 4);
    dst = wire::get16(b + 6);
    if (!validNodeId(src) || !validNodeId(dst) || src == dst) return false;
    seq = wire::get16(b + 8);
    ctLen = wire::get16(b + 10);
    if (seq == 0 || ctLen > kMaxPlaintext || kOverhead + ctLen != len) return false;
    type = MessageType(b[1]);
    return true;
}

}  // namespace

// ---- KeyBank ------------------------------------------------------------------------------------
Status KeyBank::add(NodeId node, DeviceKey8 key, const MacAddr& mac, bool allowed) {
    if (!validNodeId(node) || key == 0 || !validUnicastMac(mac)) return Status::Invalid;
    if (count_ >= entries_.size()) return Status::Full;
    for (std::size_t i = 0; i < count_; ++i) {
        if (entries_[i].node == node || entries_[i].key == key ||
            constantTimeEqual(entries_[i].mac.data(), mac.data(), 6)) {
            return Status::Invalid;
        }
    }
    entries_[count_++] = {node, key, mac, allowed};
    return Status::Ok;
}

bool KeyBank::verify(NodeId node, DeviceKey8 key, const MacAddr& mac) const {
    if (!validNodeId(node) || key == 0 || !validUnicastMac(mac)) return false;
    for (std::size_t i = 0; i < count_; ++i) {
        const auto& e = entries_[i];
        if (e.node == node && e.key == key && constantTimeEqual(e.mac.data(), mac.data(), 6)) {
            return e.allowed;
        }
    }
    return false;
}

Status KeyBank::setAllowed(NodeId node, bool allowed) {
    for (std::size_t i = 0; i < count_; ++i) {
        if (entries_[i].node == node) {
            entries_[i].allowed = allowed;
            return Status::Ok;
        }
    }
    return Status::MissingPeer;
}

bool KeyBank::find(NodeId node, KeyBankEntry& out) const {
    for (std::size_t i = 0; i < count_; ++i) {
        if (entries_[i].node == node) {
            out = entries_[i];
            return true;
        }
    }
    return false;
}

// ---- SecuritySessionManager ---------------------------------------------------------------------
MessageId SecuritySessionManager::messageIdFor(NodeId src, NodeId dst, std::uint16_t sequence) {
    const std::uint32_t mixed = (std::uint32_t(src) * 0x9e3779b1u) ^
                                (std::uint32_t(dst) * 0x85ebca6bu) ^ std::uint32_t(sequence);
    return mixed ? mixed : 1u;
}

SecuritySessionManager::Peer* SecuritySessionManager::find(NodeId id) {
    for (std::size_t i = 0; i < keys_.peerCount; ++i) {
        if (peers_[i].id == id) return &peers_[i];
    }
    return nullptr;
}

const SecuritySessionManager::Peer* SecuritySessionManager::find(NodeId id) const {
    for (std::size_t i = 0; i < keys_.peerCount; ++i) {
        if (peers_[i].id == id) return &peers_[i];
    }
    return nullptr;
}

void SecuritySessionManager::wipe() {
    for (auto& p : peers_) p = {};
    keys_.localKey = 0;
    keys_.boot = 0;
    keys_ = {};
    diag_ = {};
    joinSeq_ = 0;
    begun_ = false;
}

void SecuritySessionManager::reject(RejectReason r, std::uint32_t SecurityDiagnostics::*counter) {
    diag_.lastReject = r;
    if (counter) ++(diag_.*counter);
}

Status SecuritySessionManager::begin(const KeyStore& keys, std::uint16_t maxSequence) {
    wipe();
    if (!validNodeId(keys.local) || keys.boot == 0 || keys.localKey == 0) return Status::Invalid;
    if (keys.peerCount > kPeersMax) return Status::Invalid;

    keys_ = keys;
    maxSequence_ = maxSequence ? maxSequence : 0xFFFEu;

    for (std::size_t i = 0; i < keys_.peerCount; ++i) {
        const auto& rec = keys_.peers[i];
        if (!validNodeId(rec.peer) || rec.peer == keys_.local) { wipe(); return Status::Invalid; }
        for (std::size_t j = 0; j < i; ++j) {
            if (peers_[j].id == rec.peer) { wipe(); return Status::Invalid; }
        }
        const DeviceKey8 peerKey = rec.key ? rec.key : (keys_.isGatekeeper ? DeviceKey8(0) : keys_.localKey);
        if (rec.verified && peerKey == 0) { wipe(); return Status::Invalid; }
        peers_[i].id = rec.peer;
        peers_[i].key = peerKey;
        peers_[i].mac = rec.mac;
        peers_[i].session.active = rec.verified;
        peers_[i].session.id = makeSessionId(keys_.boot, rec.peer);
    }
    begun_ = true;
    return Status::Ok;
}

Status SecuritySessionManager::buildJoinRequest(NodeId gatekeeper, Frame& out) {
    out = {};
    if (!begun_) return Status::NotConfigured;
    if (!validNodeId(gatekeeper) || gatekeeper == keys_.local || !validUnicastMac(keys_.localMac)) {
        return Status::Invalid;
    }
    if (++joinSeq_ == 0) joinSeq_ = 1;
    auto* b = out.bytes.data();
    b[0] = kProtocolVersion;
    b[1] = std::uint8_t(ControlPlaneType::JOIN_REQ);
    wire::put16(b + 2, 0);
    wire::put16(b + 4, keys_.local);
    wire::put16(b + 6, gatekeeper);
    b[8] = keys_.localKey;
    std::memcpy(b + 9, keys_.localMac.data(), 6);
    wire::put16(b + 15, joinSeq_);
    wire::put16(b + 17, crc16Ccitt(keys_.localKey, ByteSpan(b, 17)));
    out.size = kJoinReqSize;
    return Status::Ok;
}

Status SecuritySessionManager::consumeJoinResponse(NodeId gatekeeper, ByteSpan frame, bool& outAllowed) {
    outAllowed = false;
    if (!begun_) return Status::NotConfigured;
    if (!frame.data || frame.size != kJoinRespSize) return Status::Invalid;
    const auto* b = frame.data;
    if (b[0] != kProtocolVersion || b[1] != std::uint8_t(ControlPlaneType::JOIN_RESP) ||
        wire::get16(b + 2) != 0) return Status::Invalid;
    const NodeId src = wire::get16(b + 4), dst = wire::get16(b + 6);
    if (src != gatekeeper || dst != keys_.local) return Status::SecurityUnavailable;
    std::uint8_t exp[2]{};
    wire::put16(exp, crc16Ccitt(keys_.localKey, ByteSpan(b, 11)));
    if (!constantTimeEqual(exp, b + 11, 2)) return Status::SecurityUnavailable;

    Peer* p = find(gatekeeper);
    if (!p) return Status::MissingPeer;
    if (b[8] == kJoinDecisionAllow) {
        p->session.active = true;
        outAllowed = true;
        ++diag_.joinsApproved;
        return Status::Ok;
    }
    p->session.active = false;
    reject(RejectReason::JoinBlocked, &SecurityDiagnostics::joinsBlocked);
    return Status::Ok;
}

Status SecuritySessionManager::handleJoinRequest(const KeyBank& bank, ByteSpan reqFrame, Frame& outResp,
                                                 bool& outAllowed, NodeId& outNode) {
    outResp = {};
    outAllowed = false;
    outNode = 0;
    if (!begun_) return Status::NotConfigured;
    if (!reqFrame.data || reqFrame.size != kJoinReqSize) return Status::Invalid;
    const auto* b = reqFrame.data;
    if (b[0] != kProtocolVersion || b[1] != std::uint8_t(ControlPlaneType::JOIN_REQ) ||
        wire::get16(b + 2) != 0) return Status::Invalid;

    const NodeId src = wire::get16(b + 4), dst = wire::get16(b + 6);
    const DeviceKey8 devKey = b[8];
    const std::uint16_t seq = wire::get16(b + 15);
    if (!validNodeId(src) || dst != keys_.local || src == keys_.local || devKey == 0 || seq == 0) {
        return Status::Invalid;
    }
    MacAddr mac{};
    std::memcpy(mac.data(), b + 9, 6);
    if (!validUnicastMac(mac)) return Status::Invalid;

    std::uint8_t exp[2]{};
    wire::put16(exp, crc16Ccitt(devKey, ByteSpan(b, 17)));
    if (!constantTimeEqual(exp, b + 17, 2)) {
        reject(RejectReason::AuthFailure, &SecurityDiagnostics::authFailures);
        return Status::SecurityUnavailable;
    }

    outNode = src;
    const bool verified = bank.verify(src, devKey, mac);
    Peer* p = find(src);
    if (verified) {
        if (!p && keys_.peerCount < kPeersMax) {
            p = &peers_[keys_.peerCount++];
            p->id = src;
        }
        if (p) {
            p->key = devKey;
            p->mac = mac;
            p->session.active = true;
            p->session.id = makeSessionId(keys_.boot, src);
        }
        outAllowed = (p != nullptr);
        if (outAllowed) ++diag_.joinsApproved;
    } else {
        if (p) p->session.active = false;
        reject(RejectReason::JoinBlocked, &SecurityDiagnostics::joinsBlocked);
    }

    auto* r = outResp.bytes.data();
    r[0] = kProtocolVersion;
    r[1] = std::uint8_t(ControlPlaneType::JOIN_RESP);
    wire::put16(r + 2, 0);
    wire::put16(r + 4, keys_.local);
    wire::put16(r + 6, src);
    r[8] = outAllowed ? kJoinDecisionAllow : kJoinDecisionBlock;
    wire::put16(r + 9, seq);
    wire::put16(r + 11, crc16Ccitt(devKey, ByteSpan(r, 11)));
    outResp.size = kJoinRespSize;
    return Status::Ok;
}

void SecuritySessionManager::blockPeer(NodeId peer) {
    if (Peer* p = find(peer)) p->session.active = false;
}

bool SecuritySessionManager::ready(NodeId peer) const {
    if (!begun_) return false;
    const Peer* p = find(peer);
    return p && p->session.active && p->key != 0;
}

bool SecuritySessionManager::peerKeyFingerprint(NodeId peer, Fingerprint& out) const {
    out = {};
    if (!begun_) return false;
    const Peer* p = find(peer);
    if (!p || !p->session.active || p->key == 0) return false;
    out[0] = std::uint8_t((p->id >> 8) & 0xFFu);
    out[1] = std::uint8_t(p->id & 0xFFu);
    out[2] = p->key;
    std::memcpy(out.data() + 3, p->mac.data(), 6);
    for (std::size_t i = 9; i < out.size(); ++i) {
        out[i] = std::uint8_t((i * 17u + p->id + p->key) ^ 0x5Au);
    }
    return true;
}

bool SecuritySessionManager::sessionInfo(NodeId peer, std::uint64_t& sessionId, std::uint64_t& txSeq,
                                         std::uint64_t& rxMax) const {
    sessionId = txSeq = rxMax = 0;
    const Peer* p = find(peer);
    if (!begun_ || !p || !p->session.active) return false;
    sessionId = p->session.id;
    txSeq = p->session.txSeq;
    rxMax = p->session.rxMax;
    return true;
}

void SecuritySessionManager::invalidateSession(NodeId peer) {
    if (Peer* p = find(peer)) {
        p->session.active = false;
        p->session.rxMax = 0;
        p->session.rxMask = 0;
    }
}

void SecuritySessionManager::invalidateAllSessions() {
    for (std::size_t i = 0; i < keys_.peerCount; ++i) {
        peers_[i].session.active = false;
        peers_[i].session.rxMax = 0;
        peers_[i].session.rxMask = 0;
    }
}

bool SecuritySessionManager::authorise(const AuthContext& ctx, ResourceId resource, Action action) const {
    if (!begun_ || !ctx.authenticated || !validNodeId(ctx.peer) || resource == 0) return false;
    if (resourceOwner(resource) != keys_.local) return false;
    if (unsigned(action) < 1 || unsigned(action) > 5) return false;
    const Peer* p = find(ctx.peer);
    return p && p->session.active && p->session.id == ctx.sessionId;
}

Status SecuritySessionManager::seal(NodeId endpoint, MessageType type, std::uint16_t flags,
                                    ByteSpan plaintext, Frame& out) {
    out = {};
    if (!begun_) return Status::NotConfigured;
    if (!validMessageType(std::uint8_t(type)) || (flags & ~kValidFlagsMask) != 0) {
        reject(RejectReason::BadFlags, &SecurityDiagnostics::malformedFrames);
        return Status::Invalid;
    }
    if (plaintext.size > kMaxPlaintext || (plaintext.size && !plaintext.data)) {
        reject(RejectReason::PayloadTooLarge, &SecurityDiagnostics::malformedFrames);
        return Status::Invalid;
    }
    Peer* p = find(endpoint);
    if (!p) { reject(RejectReason::UnknownPeer); return Status::MissingPeer; }
    if (!p->session.active || p->key == 0) { reject(RejectReason::NoSession); return Status::SecurityUnavailable; }
    if (p->session.txSeq >= maxSequence_ || p->session.txSeq >= 0xFFFFu) {
        reject(RejectReason::CounterExhausted, &SecurityDiagnostics::counterExhausted);
        invalidateSession(endpoint);
        return Status::SecurityUnavailable;
    }

    const std::uint16_t nextSeq = std::uint16_t(p->session.txSeq + 1u);
    auto* b = out.bytes.data();
    b[0] = kProtocolVersion;
    b[1] = std::uint8_t(type);
    wire::put16(b + 2, flags);
    wire::put16(b + 4, keys_.local);
    wire::put16(b + 6, p->id);
    wire::put16(b + 8, nextSeq);
    wire::put16(b + 10, std::uint16_t(plaintext.size));

    xor8Transform(p->key, nextSeq, plaintext, b + kHeaderSize);

    std::uint16_t crc = crc16Step(0xFFFFu, p->key);
    for (std::size_t i = 0; i < kHeaderSize; ++i) crc = crc16Step(crc, b[i]);
    for (std::size_t i = 0; i < plaintext.size; ++i) crc = crc16Step(crc, plaintext.data[i]);
    wire::put16(b + kHeaderSize + plaintext.size, crc);

    p->session.txSeq = nextSeq;
    out.size = kOverhead + plaintext.size;
    ++diag_.sealedFrames;
    return Status::Ok;
}

bool SecuritySessionManager::replayOk(const Session& s, std::uint16_t seq) const {
    if (seq == 0) return false;
    if (s.rxMax == 0 || seq > s.rxMax) return true;
    const std::uint64_t delta = s.rxMax - seq;
    if (delta >= 64) return false;
    return ((s.rxMask >> delta) & 1ull) == 0ull;
}

void SecuritySessionManager::replayCommit(Session& s, std::uint16_t seq) {
    if (s.rxMax == 0) {
        s.rxMax = seq;
        s.rxMask = 1ull;
        return;
    }
    if (seq > s.rxMax) {
        const std::uint64_t shift = seq - s.rxMax;
        s.rxMask = (shift >= 64) ? 1ull : ((s.rxMask << shift) | 1ull);
        s.rxMax = seq;
    } else {
        s.rxMask |= (1ull << (s.rxMax - seq));
    }
}

Status SecuritySessionManager::decryptData(const Peer& p, const Session& s, ByteSpan frame,
                                           VerifiedMessage& out, bool outboundOwn) {
    NodeId src = 0, dst = 0;
    MessageType type = MessageType::HEARTBEAT;
    std::uint16_t flags = 0, seq = 0, ctLen = 0;
    if (!frame.data || !validateDataHeader(frame.data, frame.size, src, dst, type, flags, seq, ctLen)) {
        reject(RejectReason::Malformed, &SecurityDiagnostics::malformedFrames);
        return Status::Invalid;
    }
    const NodeId expectedSrc = outboundOwn ? keys_.local : p.id;
    const NodeId expectedDst = outboundOwn ? p.id : keys_.local;
    if (src != expectedSrc || dst != expectedDst) {
        reject(RejectReason::WrongDestination, &SecurityDiagnostics::authFailures);
        return Status::SecurityUnavailable;
    }
    if (!s.active || p.key == 0) { reject(RejectReason::NoSession); return Status::SecurityUnavailable; }
    if (!outboundOwn && !replayOk(s, seq)) {
        reject(RejectReason::Replay, &SecurityDiagnostics::replayRejected);
        return Status::SecurityUnavailable;
    }

    out = {};
    xor8Transform(p.key, seq, ByteSpan(frame.data + kHeaderSize, ctLen), out.plaintext.data());

    std::uint16_t crc = crc16Step(0xFFFFu, p.key);
    for (std::size_t i = 0; i < kHeaderSize; ++i) crc = crc16Step(crc, frame.data[i]);
    for (std::size_t i = 0; i < ctLen; ++i) crc = crc16Step(crc, out.plaintext[i]);
    std::uint8_t expCrc[2]{};
    wire::put16(expCrc, crc);
    if (!constantTimeEqual(expCrc, frame.data + kHeaderSize + ctLen, 2)) {
        secureZero(out.plaintext.data(), out.plaintext.size());
        reject(RejectReason::AuthFailure, &SecurityDiagnostics::authFailures);
        return Status::SecurityUnavailable;
    }

    out.source = src;
    out.destination = dst;
    out.type = type;
    out.flags = flags;
    out.sessionId = s.id;
    out.sequence = seq;
    out.size = ctLen;
    out.auth = {src, s.id, 1, true};
    return Status::Ok;
}

Status SecuritySessionManager::open(NodeId expectedPeer, ByteSpan frame, VerifiedMessage& out) {
    out = {};
    if (!begun_) return Status::NotConfigured;
    Peer* p = find(expectedPeer);
    if (!p) { reject(RejectReason::UnknownPeer); return Status::MissingPeer; }
    const Status s = decryptData(*p, p->session, frame, out, false);
    if (s != Status::Ok) return s;
    replayCommit(p->session, std::uint16_t(out.sequence));
    ++diag_.openedFrames;
    return Status::Ok;
}

Status SecuritySessionManager::parseUntrustedSourceHint(ByteSpan frame, NodeId& source) const {
    source = 0;
    if (!frame.data || frame.size < 8 || frame.size > kFrameMax) return Status::Invalid;
    if (frame.data[0] != kProtocolVersion) return Status::Invalid;
    const std::uint8_t t = frame.data[1];
    const NodeId src = wire::get16(frame.data + 4);
    const NodeId dst = wire::get16(frame.data + 6);
    if (!validNodeId(src) || !validNodeId(dst) || src == dst) return Status::Invalid;
    if (validMessageType(t)) {
        NodeId s2 = 0, d2 = 0; MessageType mt{}; std::uint16_t fl = 0, sq = 0, cl = 0;
        if (!validateDataHeader(frame.data, frame.size, s2, d2, mt, fl, sq, cl)) return Status::Invalid;
    } else if (t == std::uint8_t(ControlPlaneType::JOIN_REQ)) {
        if (frame.size != kJoinReqSize) return Status::Invalid;
    } else if (t == std::uint8_t(ControlPlaneType::JOIN_RESP)) {
        if (frame.size != kJoinRespSize) return Status::Invalid;
    } else {
        return Status::Invalid;
    }
    source = src;
    return Status::Ok;
}

Status SecuritySessionManager::inspect(NodeId expectedPeer, ByteSpan frame, bool outbound, FrameInfo& out) {
    out = {};
    if (!begun_) return Status::NotConfigured;
    if (!frame.data || frame.size < 8 || frame.size > kFrameMax) return Status::Invalid;
    const std::uint8_t t = frame.data[1];

    if (validMessageType(t)) {
        Peer* p = find(expectedPeer);
        if (!p) return Status::MissingPeer;
        VerifiedMessage msg{};
        const Status s = decryptData(*p, p->session, frame, msg, outbound);
        if (s != Status::Ok) return s;
        out.cls = FrameClass::Data;
        out.type = msg.type;
        out.source = msg.source;
        out.destination = msg.destination;
        out.id = messageIdFor(msg.source, msg.destination, std::uint16_t(msg.sequence));
        out.expectsAcknowledgement = (msg.flags & kFlagExpectsAck) != 0;
        out.recoveryProbe = (msg.flags & kFlagRecoveryProbe) != 0;
        out.securityControl = false;
        if (msg.type == MessageType::HEARTBEAT && (msg.flags & kFlagRouterAck) != 0) {
            if (msg.size != 4) return Status::Invalid;
            out.acknowledgementFor = wire::get32(msg.plaintext.data());
            if (out.acknowledgementFor == 0) return Status::Invalid;
            out.expectsAcknowledgement = false;
            if (!outbound) replayCommit(p->session, std::uint16_t(msg.sequence));
        }
        secureZero(msg.plaintext.data(), msg.plaintext.size());
        return Status::Ok;
    }

    if (t == std::uint8_t(ControlPlaneType::JOIN_REQ)) {
        if (frame.size != kJoinReqSize || frame.data[0] != kProtocolVersion || wire::get16(frame.data + 2) != 0) {
            return Status::Invalid;
        }
        const NodeId src = wire::get16(frame.data + 4), dst = wire::get16(frame.data + 6);
        const DeviceKey8 k = frame.data[8];
        const std::uint16_t seq = wire::get16(frame.data + 15);
        const NodeId expSrc = outbound ? keys_.local : expectedPeer;
        const NodeId expDst = outbound ? expectedPeer : keys_.local;
        if (src != expSrc || dst != expDst || k == 0 || seq == 0) return Status::SecurityUnavailable;
        std::uint8_t exp[2]{};
        wire::put16(exp, crc16Ccitt(k, ByteSpan(frame.data, 17)));
        if (!constantTimeEqual(exp, frame.data + 17, 2)) return Status::SecurityUnavailable;
        out.cls = FrameClass::JoinControl;
        out.id = fnv1aNonZero(frame.data, frame.size);
        out.securityControl = true;
        out.source = src;
        out.destination = dst;
        return Status::Ok;
    }

    if (t == std::uint8_t(ControlPlaneType::JOIN_RESP)) {
        if (frame.size != kJoinRespSize || frame.data[0] != kProtocolVersion || wire::get16(frame.data + 2) != 0) {
            return Status::Invalid;
        }
        const NodeId src = wire::get16(frame.data + 4), dst = wire::get16(frame.data + 6);
        const std::uint8_t decision = frame.data[8];
        const std::uint16_t seq = wire::get16(frame.data + 9);
        const NodeId expSrc = outbound ? keys_.local : expectedPeer;
        const NodeId expDst = outbound ? expectedPeer : keys_.local;
        if (src != expSrc || dst != expDst || seq == 0 ||
            (decision != kJoinDecisionBlock && decision != kJoinDecisionAllow)) {
            return Status::SecurityUnavailable;
        }
        if (!outbound) {
            std::uint8_t exp[2]{};
            wire::put16(exp, crc16Ccitt(keys_.localKey, ByteSpan(frame.data, 11)));
            if (!constantTimeEqual(exp, frame.data + 11, 2)) return Status::SecurityUnavailable;
        } else if (decision == kJoinDecisionAllow) {
            const Peer* p = find(expectedPeer);
            if (!p || p->key == 0) return Status::SecurityUnavailable;
            std::uint8_t exp[2]{};
            wire::put16(exp, crc16Ccitt(p->key, ByteSpan(frame.data, 11)));
            if (!constantTimeEqual(exp, frame.data + 11, 2)) return Status::SecurityUnavailable;
        }
        out.cls = FrameClass::JoinControl;
        out.id = fnv1aNonZero(frame.data, frame.size);
        out.securityControl = true;
        out.source = src;
        out.destination = dst;
        return Status::Ok;
    }

    return Status::Invalid;
}

}  // namespace home::m05
