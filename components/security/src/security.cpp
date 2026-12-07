#include "home/security.hpp"
#include <algorithm>
#include <cstring>

namespace home::m05 {
namespace {

bool nonzero(const std::uint8_t* p, std::size_t n) {
    std::uint8_t any = 0;
    for (std::size_t i = 0; i < n; ++i) any = std::uint8_t(any | p[i]);
    return any != 0;
}

template <std::size_t N>
bool nonzero(const std::array<std::uint8_t, N>& a) { return nonzero(a.data(), N); }

std::uint32_t fnv1aNonZero(const std::uint8_t* p, std::size_t n) {
    std::uint32_t h = 2166136261u;
    for (std::size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 16777619u; }
    return h ? h : 1u;
}

std::size_t buildTranscript(const std::array<std::uint8_t, 16>& initNonce,
                            const std::array<std::uint8_t, 16>& respNonce,
                            BootId initBoot, BootId respBoot, NodeId initId, NodeId respId,
                            const Fingerprint& initFp, const Fingerprint& respFp,
                            std::uint8_t out[146]) {
    static constexpr char kTag[] = "ELEC520-M05-V1-TRANSCRIPT";  // 25 bytes
    std::size_t pos = 0;
    std::memcpy(out + pos, kTag, 25); pos += 25;
    out[pos++] = kProtocolVersion;
    wire::put16(out + pos, kSuiteHkdfSha256Aes256Gcm); pos += 2;
    out[pos++] = 1;  // role initiator
    wire::put16(out + pos, initId); pos += 2;
    wire::put64(out + pos, initBoot); pos += 8;
    out[pos++] = 2;  // role responder
    wire::put16(out + pos, respId); pos += 2;
    wire::put64(out + pos, respBoot); pos += 8;
    std::memcpy(out + pos, initNonce.data(), 16); pos += 16;
    std::memcpy(out + pos, respNonce.data(), 16); pos += 16;
    std::memcpy(out + pos, initFp.data(), 32); pos += 32;
    std::memcpy(out + pos, respFp.data(), 32); pos += 32;
    return pos;  // 146
}

bool validNodeId(NodeId n) { return n != ids::kReserved0 && n != ids::kReservedFFFF; }

bool validMessageType(std::uint8_t t) { return t >= kMessageTypeMin && t <= kMessageTypeMax; }

bool validateDataHeader(const std::uint8_t* b, std::size_t len, NodeId& src, NodeId& dst,
                        MessageType& type, std::uint16_t& flags, std::uint64_t& sessId,
                        std::uint64_t& seq, std::uint16_t& ctLen) {
    if (len < kOverhead || len > kMaxDataFrame) return false;
    if (b[0] != kProtocolVersion || !validMessageType(b[1])) return false;
    flags = wire::get16(b + 2);
    if ((flags & ~kValidFlagsMask) != 0) return false;
    src = wire::get16(b + 4);
    dst = wire::get16(b + 6);
    if (!validNodeId(src) || !validNodeId(dst) || src == dst) return false;
    sessId = wire::get64(b + 8);
    seq = wire::get64(b + 16);
    ctLen = wire::get16(b + 24);
    const std::uint16_t reserved = wire::get16(b + 26);
    if (reserved != 0 || ctLen > kMaxPlaintext || kOverhead + ctLen != len || sessId == 0 || seq == 0) {
        return false;
    }
    type = MessageType(b[1]);
    return true;
}

}  // namespace

MessageId SecuritySessionManager::messageIdFor(std::uint64_t sessionId, std::uint64_t sequence) {
    const std::uint32_t hi = std::uint32_t(sessionId >> 32);
    const std::uint32_t lo = std::uint32_t(sessionId & 0xffffffffu);
    const std::uint32_t mixed = std::uint32_t(((hi ^ lo) * 0x9e3779b1u) ^ std::uint32_t(sequence) ^
                                              std::uint32_t((sequence >> 32) * 0x85ebca6bu));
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

void SecuritySessionManager::wipeSession(Session& s) {
    secureZero(s.kTx.data(), s.kTx.size());
    secureZero(s.kRx.data(), s.kRx.size());
    secureZero(s.pTx.data(), s.pTx.size());
    secureZero(s.pRx.data(), s.pRx.size());
    secureZero(s.respConfirm.data(), s.respConfirm.size());
    secureZero(s.lastConfirm.bytes.data(), s.lastConfirm.bytes.size());
    s = {};
}

void SecuritySessionManager::wipePending(Pending& p) {
    secureZero(p.kI2R.data(), p.kI2R.size());
    secureZero(p.kR2I.data(), p.kR2I.size());
    secureZero(p.confI.data(), p.confI.size());
    secureZero(p.respConfirm.data(), p.respConfirm.size());
    secureZero(p.pI2R.data(), p.pI2R.size());
    secureZero(p.pR2I.data(), p.pR2I.size());
    secureZero(p.lastFrame.bytes.data(), p.lastFrame.bytes.size());
    p = {};
}

void SecuritySessionManager::wipe() {
    for (auto& p : peers_) {
        wipeSession(p.session);
        wipePending(p.pending);
        secureZero(p.psk.data(), p.psk.size());
        secureZero(p.fp.data(), p.fp.size());
        p = {};
    }
    for (std::size_t i = 0; i < keys_.peerCount; ++i) {
        secureZero(keys_.peers[i].psk.data(), keys_.peers[i].psk.size());
    }
    secureZero(&keys_, sizeof(keys_));
    begun_ = false;
    clock_ = nullptr;
    crypto_ = nullptr;
    windowCount_ = 0;
    windowOpen_ = false;
}

void SecuritySessionManager::reject(RejectReason r, std::uint32_t SecurityDiagnostics::*counter) {
    diag_.lastReject = r;
    if (counter) ++(diag_.*counter);
}

Status SecuritySessionManager::begin(const KeyStore& keys, const SecurityConfig& cfg, IClock& clock,
                                     ISecurityCrypto& crypto) {
    wipe();
    if (!validNodeId(keys.local) || keys.boot == 0 || !nonzero(keys.localFingerprint) ||
        keys.peerCount == 0 || keys.peerCount > kPeersMax || keys.aclCount > kMaxAclRules ||
        !cfg.handshakeTimeoutMs || !cfg.retransmitMs || !cfg.maxSequence) {
        return Status::Invalid;
    }
    for (std::size_t i = 0; i < keys.peerCount; ++i) {
        const auto& pr = keys.peers[i];
        if (!validNodeId(pr.peer) || pr.peer == keys.local || !nonzero(pr.psk) ||
            !nonzero(pr.peerFingerprint) ||
            constantTimeEqual(pr.peerFingerprint.data(), keys.localFingerprint.data(), 32)) {
            return Status::Invalid;
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (keys.peers[j].peer == pr.peer ||
                constantTimeEqual(keys.peers[j].psk.data(), pr.psk.data(), 32) ||
                constantTimeEqual(keys.peers[j].peerFingerprint.data(), pr.peerFingerprint.data(), 32)) {
                return Status::Invalid;
            }
        }
    }
    for (std::size_t i = 0; i < keys.aclCount; ++i) {
        const auto& r = keys.acl[i];
        if (!validNodeId(r.peer) || r.resource == 0 || resourceOwner(r.resource) != keys.local ||
            (r.actions & ~kAllActionsMask) != 0) {
            return Status::Invalid;
        }
        bool peerKnown = false;
        for (std::size_t j = 0; j < keys.peerCount; ++j) {
            if (keys.peers[j].peer == r.peer) { peerKnown = true; break; }
        }
        if (!peerKnown) return Status::Invalid;
    }

    keys_ = keys;
    cfg_ = cfg;
    clock_ = &clock;
    crypto_ = &crypto;
    diag_ = {};
    for (std::size_t i = 0; i < keys_.peerCount; ++i) {
        peers_[i] = {};
        peers_[i].id = keys_.peers[i].peer;
        peers_[i].psk = keys_.peers[i].psk;
        peers_[i].fp = keys_.peers[i].peerFingerprint;
        peers_[i].isAuthority = keys_.peers[i].isAuthority;
    }
    begun_ = true;
    return Status::Ok;
}

bool SecuritySessionManager::rateAllow(Peer& p) {
    const Millis now = clock_->now();
    if (p.everCostly && now >= p.lastCostlyAt && (now - p.lastCostlyAt) < cfg_.peerMinIntervalMs) {
        reject(RejectReason::RateLimited, &SecurityDiagnostics::rateLimited);
        return false;
    }
    if (!windowOpen_ || now < windowStart_ || (now - windowStart_) >= cfg_.globalWindowMs) {
        windowOpen_ = true;
        windowStart_ = now;
        windowCount_ = 0;
    }
    if (windowCount_ >= cfg_.globalBurst) {
        reject(RejectReason::RateLimited, &SecurityDiagnostics::rateLimited);
        return false;
    }
    p.everCostly = true;
    p.lastCostlyAt = now;
    ++windowCount_;
    return true;
}

bool SecuritySessionManager::computeInitMac(const Peer& p, const std::uint8_t hdr40[40], NodeId initId,
                                            NodeId respId, std::uint8_t out[32]) const {
    static constexpr char kInitLabel[] = "ELEC520-M05-V1-INIT";  // 19 bytes
    std::uint8_t buf[19 + 40 + 32 + 32];
    std::size_t pos = 0;
    std::memcpy(buf + pos, kInitLabel, 19); pos += 19;
    std::memcpy(buf + pos, hdr40, 40); pos += 40;
    const Fingerprint& initFp = (initId == keys_.local) ? keys_.localFingerprint : p.fp;
    const Fingerprint& respFp = (respId == keys_.local) ? keys_.localFingerprint : p.fp;
    std::memcpy(buf + pos, initFp.data(), 32); pos += 32;
    std::memcpy(buf + pos, respFp.data(), 32); pos += 32;
    const bool ok = crypto_->hmacSha256(ByteSpan(p.psk), ByteSpan(buf, pos), out);
    secureZero(buf, sizeof(buf));
    return ok;
}

bool SecuritySessionManager::derive(const Peer& p, const std::array<std::uint8_t, 16>& initNonce,
                                    const std::array<std::uint8_t, 16>& respNonce,
                                    BootId initBoot, BootId respBoot, NodeId initId, NodeId respId,
                                    Pending& out, std::uint8_t hashOut[32]) const {
    const Fingerprint& initFp = (initId == keys_.local) ? keys_.localFingerprint : p.fp;
    const Fingerprint& respFp = (respId == keys_.local) ? keys_.localFingerprint : p.fp;
    std::uint8_t transcript[146];
    const std::size_t tLen = buildTranscript(initNonce, respNonce, initBoot, respBoot, initId, respId,
                                             initFp, respFp, transcript);
    bool ok = crypto_->sha256(ByteSpan(transcript, tLen), hashOut);
    secureZero(transcript, sizeof(transcript));
    if (!ok) return false;

    const ByteSpan salt(hashOut, 32);
    const ByteSpan ikm(p.psk);
    auto expand = [&](const char* label, std::uint8_t* dst, std::size_t n) {
        return hkdfSha256(*crypto_, salt, ikm,
                          ByteSpan(reinterpret_cast<const std::uint8_t*>(label), std::strlen(label)), dst, n);
    };
    std::uint8_t sessRaw[8]{};
    std::uint8_t kConfR[32]{};
    ok = expand("ELEC520-M05-V1-KEY-I2R", out.kI2R.data(), 32) &&
         expand("ELEC520-M05-V1-KEY-R2I", out.kR2I.data(), 32) &&
         expand("ELEC520-M05-V1-NONCE-I2R", out.pI2R.data(), 4) &&
         expand("ELEC520-M05-V1-NONCE-R2I", out.pR2I.data(), 4) &&
         expand("ELEC520-M05-V1-SESSID", sessRaw, 8) &&
         expand("ELEC520-M05-V1-CONF-R", kConfR, 32) &&
         expand("ELEC520-M05-V1-CONF-I", out.confI.data(), 32);
    if (ok) {
        std::uint64_t sid = wire::get64(sessRaw);
        if (sid == 0) sid = 1;
        out.sessionId = sid;
        static constexpr char kRespLabel[] = "ELEC520-M05-V1-RESP-CONFIRM";
        std::uint8_t msg[27 + 32];
        std::memcpy(msg, kRespLabel, 27);
        std::memcpy(msg + 27, hashOut, 32);
        ok = crypto_->hmacSha256(ByteSpan(kConfR, 32), ByteSpan(msg, sizeof(msg)), out.respConfirm.data());
        secureZero(msg, sizeof(msg));
    }
    secureZero(sessRaw, sizeof(sessRaw));
    secureZero(kConfR, sizeof(kConfR));
    return ok;
}

bool SecuritySessionManager::buildInit(Peer& p, Frame& out) {
    out = {};
    if (!crypto_->randomBytes(p.pending.initNonce.data(), 16)) {
        reject(RejectReason::RngFailure, &SecurityDiagnostics::rngFailures);
        return false;
    }
    std::uint8_t hsBytes[4]{};
    if (!crypto_->randomBytes(hsBytes, 4)) {
        reject(RejectReason::RngFailure, &SecurityDiagnostics::rngFailures);
        return false;
    }
    std::uint32_t hsId = wire::get32(hsBytes);
    if (hsId == 0) hsId = 1;
    p.pending.hsId = hsId;
    p.pending.initBoot = keys_.boot;

    auto* b = out.bytes.data();
    b[0] = kProtocolVersion;
    b[1] = std::uint8_t(HandshakeType::HS_INIT);
    wire::put16(b + 2, kSuiteHkdfSha256Aes256Gcm);
    wire::put16(b + 4, keys_.local);
    wire::put16(b + 6, p.id);
    wire::put64(b + 8, keys_.boot);
    std::memcpy(b + 16, p.pending.initNonce.data(), 16);
    wire::put32(b + 32, hsId);
    wire::put32(b + 36, 0);
    if (!computeInitMac(p, b, keys_.local, p.id, b + 40)) {
        reject(RejectReason::CryptoFailure, &SecurityDiagnostics::handshakesFailed);
        return false;
    }
    out.size = kHsInitSize;
    return true;
}

bool SecuritySessionManager::buildResp(Peer& p, Frame& out) {
    out = {};
    auto* b = out.bytes.data();
    b[0] = kProtocolVersion;
    b[1] = std::uint8_t(HandshakeType::HS_RESP);
    wire::put16(b + 2, kSuiteHkdfSha256Aes256Gcm);
    wire::put16(b + 4, keys_.local);
    wire::put16(b + 6, p.id);
    wire::put64(b + 8, keys_.boot);
    std::memcpy(b + 16, p.pending.initNonce.data(), 16);
    std::memcpy(b + 32, p.pending.respNonce.data(), 16);
    wire::put32(b + 48, p.pending.hsId);
    wire::put32(b + 52, 0);
    std::memcpy(b + 56, p.pending.respConfirm.data(), 32);
    out.size = kHsRespSize;
    return true;
}

bool SecuritySessionManager::buildConfirm(Peer& p, const Session& s, Frame& out) {
    out = {};
    std::uint8_t hash[32]{};
    // Recompute transcript hash cleanly using pending's nonces/boots already validated during handleResp
    std::uint8_t transcript[146];
    const std::size_t tLen = buildTranscript(p.pending.initNonce, p.pending.respNonce,
                                             keys_.boot, p.pending.respBoot, keys_.local, p.id,
                                             keys_.localFingerprint, p.fp, transcript);
    bool ok = crypto_->sha256(ByteSpan(transcript, tLen), hash);
    secureZero(transcript, sizeof(transcript));
    if (!ok) return false;

    static constexpr char kInitConfLabel[] = "ELEC520-M05-V1-INIT-CONFIRM";
    std::uint8_t msg[27 + 32];
    std::memcpy(msg, kInitConfLabel, 27);
    std::memcpy(msg + 27, hash, 32);
    std::uint8_t mac[32]{};
    ok = crypto_->hmacSha256(ByteSpan(p.pending.confI), ByteSpan(msg, sizeof(msg)), mac);
    secureZero(msg, sizeof(msg));
    secureZero(hash, sizeof(hash));
    if (!ok) return false;

    auto* b = out.bytes.data();
    b[0] = kProtocolVersion;
    b[1] = std::uint8_t(HandshakeType::HS_CONFIRM);
    wire::put16(b + 2, kSuiteHkdfSha256Aes256Gcm);
    wire::put16(b + 4, keys_.local);
    wire::put16(b + 6, p.id);
    wire::put64(b + 8, s.id);
    wire::put64(b + 16, keys_.boot);
    wire::put32(b + 24, p.pending.hsId);
    wire::put32(b + 28, 0);
    std::memcpy(b + 32, mac, 32);
    secureZero(mac, sizeof(mac));
    out.size = kHsConfirmSize;
    return true;
}

Status SecuritySessionManager::initiate(NodeId peerId, Frame& outInit) {
    outInit = {};
    if (!begun_) return Status::NotConfigured;
    Peer* p = find(peerId);
    if (!p) { reject(RejectReason::UnknownPeer); return Status::MissingPeer; }
    if (p->pending.state != PState::None) {
        if (clock_->now() - p->pending.startedAt < cfg_.handshakeTimeoutMs) return Status::Busy;
        wipePending(p->pending);
        ++diag_.handshakesFailed;
    }
    if (!rateAllow(*p)) return Status::Busy;
    const Millis now = clock_->now();
    wipePending(p->pending);
    if (!buildInit(*p, outInit)) { wipePending(p->pending); return Status::SecurityUnavailable; }
    p->pending.state = PState::InitSent;
    p->pending.startedAt = now;
    p->pending.nextRetransmit = now + cfg_.retransmitMs;
    p->pending.attempts = 1;
    p->pending.lastFrame = outInit;
    ++diag_.handshakesStarted;
    return Status::Ok;
}

Status SecuritySessionManager::handleInit(Peer& p, ByteSpan frame, Frame& outReply, bool& hasReply) {
    if (frame.size != kHsInitSize) {
        reject(RejectReason::Malformed, &SecurityDiagnostics::malformedFrames);
        return Status::Invalid;
    }
    const auto* b = frame.data;
    const std::uint16_t suite = wire::get16(b + 2);
    const NodeId src = wire::get16(b + 4);
    const NodeId dst = wire::get16(b + 6);
    const BootId peerBoot = wire::get64(b + 8);
    const std::uint32_t hsId = wire::get32(b + 32);
    const std::uint32_t reserved = wire::get32(b + 36);
    if (b[0] != kProtocolVersion || suite != kSuiteHkdfSha256Aes256Gcm || src != p.id || dst != keys_.local ||
        peerBoot == 0 || hsId == 0 || reserved != 0) {
        reject(RejectReason::Malformed, &SecurityDiagnostics::malformedFrames);
        return Status::Invalid;
    }
    std::array<std::uint8_t, 16> nonce{};
    std::memcpy(nonce.data(), b + 16, 16);
    if (!nonzero(nonce)) {
        reject(RejectReason::Malformed, &SecurityDiagnostics::malformedFrames);
        return Status::Invalid;
    }
    // Rate-limit BEFORE HMAC/HKDF/RNG.
    if (!rateAllow(p)) return Status::Busy;

    // Verify authenticity FIRST so an unauthenticated attacker cannot disturb an existing handshake/session.
    std::uint8_t expectedMac[32]{};
    if (!computeInitMac(p, b, p.id, keys_.local, expectedMac)) {
        reject(RejectReason::CryptoFailure, &SecurityDiagnostics::handshakesFailed);
        return Status::SecurityUnavailable;
    }
    const bool macOk = constantTimeEqual(expectedMac, b + 40, 32);
    secureZero(expectedMac, sizeof(expectedMac));
    if (!macOk) {
        reject(RejectReason::AuthFailure, &SecurityDiagnostics::authFailures);
        return Status::SecurityUnavailable;
    }

    // Reject stale boot counters & duplicate HS_INIT nonces for an earlier or same handshake.
    if (peerBoot < p.lastPeerBoot) {
        reject(RejectReason::StaleBoot, &SecurityDiagnostics::handshakesFailed);
        return Status::SecurityUnavailable;
    }
    // Retransmit check: if we are already RespSent for this exact (peerBoot, initNonce, hsId), re-emit lastFrame.
    if (p.pending.state == PState::RespSent && p.pending.initBoot == peerBoot &&
        p.pending.hsId == hsId && constantTimeEqual(p.pending.initNonce.data(), nonce.data(), 16)) {
        outReply = p.pending.lastFrame;
        hasReply = true;
        return Status::Ok;
    }
    // Simultaneous initiation arbitration: deterministic NodeId tie-break.
    if (p.pending.state == PState::InitSent) {
        if (keys_.local < p.id) {
            // Lower NodeId stays Initiator and drops incoming HS_INIT.
            ++diag_.simultaneousResolved;
            hasReply = false;
            return Status::Ok;
        }
        // Higher NodeId yields Initiator role and transitions cleanly to Responder.
        wipePending(p.pending);
        ++diag_.simultaneousResolved;
    }
    // Replay suppression of identical old HS_INIT nonce within the same boot epoch.
    if (p.haveInitNonce && peerBoot == p.lastPeerBoot &&
        constantTimeEqual(p.lastInitNonce.data(), nonce.data(), 16)) {
        reject(RejectReason::StaleDuplicate, &SecurityDiagnostics::replayRejected);
        return Status::SecurityUnavailable;
    }

    Pending next{};
    next.state = PState::RespSent;
    next.initNonce = nonce;
    next.initBoot = peerBoot;
    next.respBoot = keys_.boot;
    next.hsId = hsId;
    if (!crypto_->randomBytes(next.respNonce.data(), 16)) {
        wipePending(next);
        reject(RejectReason::RngFailure, &SecurityDiagnostics::rngFailures);
        return Status::SecurityUnavailable;
    }
    std::uint8_t tHash[32]{};
    const bool derived = derive(p, next.initNonce, next.respNonce, next.initBoot, next.respBoot,
                                p.id, keys_.local, next, tHash);
    secureZero(tHash, sizeof(tHash));
    if (!derived) {
        wipePending(next);
        reject(RejectReason::CryptoFailure, &SecurityDiagnostics::handshakesFailed);
        return Status::SecurityUnavailable;
    }

    // Do NOT activate session yet — explicit key confirmation (HS_CONFIRM) is mandatory.
    wipePending(p.pending);
    p.pending = next;
    wipePending(next);
    const Millis now = clock_->now();
    p.pending.startedAt = now;
    p.pending.nextRetransmit = now + cfg_.retransmitMs;
    p.pending.attempts = 1;
    p.lastPeerBoot = peerBoot;
    p.lastInitNonce = nonce;
    p.haveInitNonce = true;
    p.lastHsId = hsId;

    buildResp(p, outReply);
    p.pending.lastFrame = outReply;
    hasReply = true;
    ++diag_.handshakesStarted;
    return Status::Ok;
}

Status SecuritySessionManager::handleResp(Peer& p, ByteSpan frame, Frame& outReply, bool& hasReply) {
    if (frame.size != kHsRespSize) {
        reject(RejectReason::Malformed, &SecurityDiagnostics::malformedFrames);
        return Status::Invalid;
    }
    const auto* b = frame.data;
    const std::uint16_t suite = wire::get16(b + 2);
    const NodeId src = wire::get16(b + 4);
    const NodeId dst = wire::get16(b + 6);
    const BootId respBoot = wire::get64(b + 8);
    const std::uint32_t hsId = wire::get32(b + 48);
    const std::uint32_t reserved = wire::get32(b + 52);
    if (b[0] != kProtocolVersion || suite != kSuiteHkdfSha256Aes256Gcm || src != p.id || dst != keys_.local ||
        respBoot == 0 || hsId == 0 || reserved != 0) {
        reject(RejectReason::Malformed, &SecurityDiagnostics::malformedFrames);
        return Status::Invalid;
    }

    // If our session is already active and responder retransmitted identical HS_RESP, re-send HS_CONFIRM.
    if (p.pending.state == PState::None && p.session.active && p.session.initiator && p.lastHsId == hsId &&
        p.lastPeerBoot == respBoot && constantTimeEqual(p.session.respConfirm.data(), b + 56, 32) &&
        p.session.lastConfirm.size == kHsConfirmSize) {
        outReply = p.session.lastConfirm;
        hasReply = true;
        return Status::Ok;
    }
    if (p.pending.state != PState::InitSent || p.pending.hsId != hsId) {
        reject(RejectReason::BadState);
        return Status::Invalid;
    }
    if (!constantTimeEqual(b + 16, p.pending.initNonce.data(), 16)) {
        reject(RejectReason::SessionMismatch, &SecurityDiagnostics::authFailures);
        return Status::SecurityUnavailable;
    }
    if (respBoot < p.lastPeerBoot) {
        reject(RejectReason::StaleBoot, &SecurityDiagnostics::handshakesFailed);
        return Status::SecurityUnavailable;
    }
    std::array<std::uint8_t, 16> respNonce{};
    std::memcpy(respNonce.data(), b + 32, 16);
    if (!nonzero(respNonce)) {
        reject(RejectReason::Malformed, &SecurityDiagnostics::malformedFrames);
        return Status::Invalid;
    }

    Pending derived = p.pending;
    derived.respNonce = respNonce;
    derived.respBoot = respBoot;
    std::uint8_t tHash[32]{};
    const bool ok = derive(p, derived.initNonce, derived.respNonce, keys_.boot, respBoot,
                           keys_.local, p.id, derived, tHash);
    secureZero(tHash, sizeof(tHash));
    if (!ok || !constantTimeEqual(derived.respConfirm.data(), b + 56, 32)) {
        wipePending(derived);
        reject(RejectReason::AuthFailure, &SecurityDiagnostics::authFailures);
        return Status::SecurityUnavailable;
    }

    // Activate initiator session (explicit key confirmation from Responder verified).
    Session nextSess{};
    nextSess.active = true;
    nextSess.initiator = true;
    nextSess.id = derived.sessionId;
    nextSess.txSeq = 0;
    nextSess.rxMax = 0;
    nextSess.rxMask = 0;
    nextSess.kTx = derived.kI2R;
    nextSess.kRx = derived.kR2I;
    nextSess.pTx = derived.pI2R;
    nextSess.pRx = derived.pR2I;
    nextSess.respConfirm = derived.respConfirm;

    p.pending = derived;
    wipePending(derived);
    if (!buildConfirm(p, nextSess, outReply)) {
        wipeSession(nextSess);
        reject(RejectReason::CryptoFailure, &SecurityDiagnostics::handshakesFailed);
        return Status::SecurityUnavailable;
    }
    nextSess.lastConfirm = outReply;
    wipeSession(p.session);
    p.session = nextSess;
    wipeSession(nextSess);
    p.lastPeerBoot = respBoot;
    p.lastHsId = hsId;
    wipePending(p.pending);
    hasReply = true;
    ++diag_.handshakesCompleted;
    return Status::Ok;
}

Status SecuritySessionManager::handleConfirm(Peer& p, ByteSpan frame, Frame&, bool& hasReply) {
    hasReply = false;
    if (frame.size != kHsConfirmSize) {
        reject(RejectReason::Malformed, &SecurityDiagnostics::malformedFrames);
        return Status::Invalid;
    }
    const auto* b = frame.data;
    const std::uint16_t suite = wire::get16(b + 2);
    const NodeId src = wire::get16(b + 4);
    const NodeId dst = wire::get16(b + 6);
    const std::uint64_t sid = wire::get64(b + 8);
    const BootId initBoot = wire::get64(b + 16);
    const std::uint32_t hsId = wire::get32(b + 24);
    const std::uint32_t reserved = wire::get32(b + 28);
    if (b[0] != kProtocolVersion || suite != kSuiteHkdfSha256Aes256Gcm || src != p.id || dst != keys_.local ||
        sid == 0 || initBoot == 0 || hsId == 0 || reserved != 0) {
        reject(RejectReason::Malformed, &SecurityDiagnostics::malformedFrames);
        return Status::Invalid;
    }
    // Idempotent duplicate HS_CONFIRM when session already activated.
    if (p.pending.state == PState::None && p.session.active && !p.session.initiator &&
        p.session.id == sid && p.lastHsId == hsId && p.lastPeerBoot == initBoot) {
        return Status::Ok;
    }
    if (p.pending.state != PState::RespSent || p.pending.sessionId != sid ||
        p.pending.initBoot != initBoot || p.pending.hsId != hsId) {
        reject(RejectReason::SessionMismatch, &SecurityDiagnostics::authFailures);
        return Status::SecurityUnavailable;
    }

    std::uint8_t transcript[146];
    std::uint8_t tHash[32]{};
    const std::size_t tLen = buildTranscript(p.pending.initNonce, p.pending.respNonce,
                                             p.pending.initBoot, p.pending.respBoot, p.id, keys_.local,
                                             p.fp, keys_.localFingerprint, transcript);
    bool ok = crypto_->sha256(ByteSpan(transcript, tLen), tHash);
    secureZero(transcript, sizeof(transcript));
    std::uint8_t expected[32]{};
    if (ok) {
        static constexpr char kLabel[] = "ELEC520-M05-V1-INIT-CONFIRM";
        std::uint8_t msg[27 + 32];
        std::memcpy(msg, kLabel, 27);
        std::memcpy(msg + 27, tHash, 32);
        ok = crypto_->hmacSha256(ByteSpan(p.pending.confI), ByteSpan(msg, sizeof(msg)), expected);
        secureZero(msg, sizeof(msg));
    }
    secureZero(tHash, sizeof(tHash));
    const bool valid = ok && constantTimeEqual(expected, b + 32, 32);
    secureZero(expected, sizeof(expected));
    if (!valid) {
        reject(RejectReason::AuthFailure, &SecurityDiagnostics::authFailures);
        return Status::SecurityUnavailable;
    }

    Session nextSess{};
    nextSess.active = true;
    nextSess.initiator = false;
    nextSess.id = p.pending.sessionId;
    nextSess.txSeq = 0;
    nextSess.rxMax = 0;
    nextSess.rxMask = 0;
    nextSess.kTx = p.pending.kR2I;
    nextSess.kRx = p.pending.kI2R;
    nextSess.pTx = p.pending.pR2I;
    nextSess.pRx = p.pending.pI2R;

    wipeSession(p.session);
    p.session = nextSess;
    wipeSession(nextSess);
    wipePending(p.pending);
    ++diag_.handshakesCompleted;
    return Status::Ok;
}

Status SecuritySessionManager::consumeHandshake(NodeId expectedPeer, ByteSpan frame, Frame& outReply,
                                                bool& hasReply) {
    outReply = {};
    hasReply = false;
    if (!begun_) return Status::NotConfigured;
    if (!frame.data || frame.size < 4 || frame.size > kFrameMax) {
        reject(RejectReason::Malformed, &SecurityDiagnostics::malformedFrames);
        return Status::Invalid;
    }
    Peer* p = find(expectedPeer);
    if (!p) { reject(RejectReason::UnknownPeer); return Status::MissingPeer; }

    switch (HandshakeType(frame.data[1])) {
    case HandshakeType::HS_INIT: return handleInit(*p, frame, outReply, hasReply);
    case HandshakeType::HS_RESP: return handleResp(*p, frame, outReply, hasReply);
    case HandshakeType::HS_CONFIRM: return handleConfirm(*p, frame, outReply, hasReply);
    default:
        reject(RejectReason::Malformed, &SecurityDiagnostics::malformedFrames);
        return Status::Invalid;
    }
}

bool SecuritySessionManager::tick(Frame& outFrame, NodeId& outPeer) {
    outFrame = {};
    outPeer = 0;
    if (!begun_) return false;
    const Millis now = clock_->now();
    for (std::size_t i = 0; i < keys_.peerCount; ++i) {
        auto& p = peers_[i];
        if (p.pending.state == PState::None) continue;
        if (now >= p.pending.startedAt && (now - p.pending.startedAt) >= cfg_.handshakeTimeoutMs) {
            wipePending(p.pending);
            ++diag_.handshakesFailed;
            continue;
        }
        if (now >= p.pending.nextRetransmit) {
            if (p.pending.attempts > cfg_.maxRetransmits) {
                wipePending(p.pending);
                ++diag_.handshakesFailed;
                continue;
            }
            outFrame = p.pending.lastFrame;
            outPeer = p.id;
            ++p.pending.attempts;
            p.pending.nextRetransmit = now + cfg_.retransmitMs;
            ++diag_.retransmits;
            return true;
        }
    }
    return false;
}

Status SecuritySessionManager::seal(NodeId endpoint, MessageType type, std::uint16_t flags,
                                    ByteSpan plaintext, Frame& out) {
    out = {};
    if (!begun_) return Status::NotConfigured;
    if (!validMessageType(std::uint8_t(type))) {
        reject(RejectReason::Malformed, &SecurityDiagnostics::malformedFrames);
        return Status::Invalid;
    }
    if ((flags & ~kValidFlagsMask) != 0) {
        reject(RejectReason::BadFlags, &SecurityDiagnostics::malformedFrames);
        return Status::Invalid;
    }
    if (plaintext.size > kMaxPlaintext || (plaintext.size && !plaintext.data)) {
        reject(RejectReason::PayloadTooLarge, &SecurityDiagnostics::malformedFrames);
        return Status::Invalid;
    }
    Peer* p = find(endpoint);
    if (!p) { reject(RejectReason::UnknownPeer); return Status::MissingPeer; }
    if (!p->session.active) { reject(RejectReason::NoSession); return Status::SecurityUnavailable; }
    if (p->session.txSeq >= cfg_.maxSequence) {
        reject(RejectReason::CounterExhausted, &SecurityDiagnostics::counterExhausted);
        invalidateSession(endpoint);
        return Status::SecurityUnavailable;
    }

    const std::uint64_t nextSeq = p->session.txSeq + 1;
    auto* b = out.bytes.data();
    b[0] = kProtocolVersion;
    b[1] = std::uint8_t(type);
    wire::put16(b + 2, flags);
    wire::put16(b + 4, keys_.local);
    wire::put16(b + 6, p->id);
    wire::put64(b + 8, p->session.id);
    wire::put64(b + 16, nextSeq);
    wire::put16(b + 24, std::uint16_t(plaintext.size));
    wire::put16(b + 26, 0);

    std::uint8_t nonce[12];
    std::memcpy(nonce, p->session.pTx.data(), 4);
    wire::put64(nonce + 4, nextSeq);
    std::uint8_t* ct = b + kHeaderSize;
    std::uint8_t* tag = ct + plaintext.size;

    const bool ok = crypto_->aes256GcmEncrypt(p->session.kTx.data(), nonce, ByteSpan(b, kHeaderSize),
                                              plaintext, ct, tag);
    secureZero(nonce, sizeof(nonce));
    if (!ok) {
        secureZero(out.bytes.data(), sizeof(out.bytes));
        reject(RejectReason::CryptoFailure);
        return Status::SecurityUnavailable;
    }
    p->session.txSeq = nextSeq;
    out.size = kOverhead + plaintext.size;
    ++diag_.sealedFrames;
    return Status::Ok;
}

bool SecuritySessionManager::replayOk(const Session& s, std::uint64_t seq) const {
    if (seq == 0) return false;
    if (s.rxMax == 0) return true;
    if (seq > s.rxMax) return true;
    const std::uint64_t delta = s.rxMax - seq;
    if (delta >= 64) return false;  // 64-bit sliding replay window: deltas 0..63 tracked
    return ((s.rxMask >> delta) & 1ull) == 0ull;
}

void SecuritySessionManager::replayCommit(Session& s, std::uint64_t seq) {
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
        const std::uint64_t delta = s.rxMax - seq;
        s.rxMask |= (1ull << delta);
    }
}

Status SecuritySessionManager::decryptData(const Peer& p, const Session& s, ByteSpan frame,
                                           VerifiedMessage& out, bool outboundOwn) {
    NodeId src = 0, dst = 0;
    MessageType type = MessageType::HEARTBEAT;
    std::uint16_t flags = 0, ctLen = 0;
    std::uint64_t sid = 0, seq = 0;
    if (!frame.data || !validateDataHeader(frame.data, frame.size, src, dst, type, flags, sid, seq, ctLen)) {
        reject(RejectReason::Malformed, &SecurityDiagnostics::malformedFrames);
        return Status::Invalid;
    }
    const NodeId expectedSrc = outboundOwn ? keys_.local : p.id;
    const NodeId expectedDst = outboundOwn ? p.id : keys_.local;
    if (src != expectedSrc || dst != expectedDst) {
        reject(RejectReason::WrongDestination, &SecurityDiagnostics::authFailures);
        return Status::SecurityUnavailable;
    }
    if (!s.active) { reject(RejectReason::NoSession); return Status::SecurityUnavailable; }
    if (sid != s.id) {
        reject(RejectReason::SessionMismatch, &SecurityDiagnostics::authFailures);
        return Status::SecurityUnavailable;
    }
    if (!outboundOwn && !replayOk(s, seq)) {
        reject(RejectReason::Replay, &SecurityDiagnostics::replayRejected);
        return Status::SecurityUnavailable;
    }

    const auto* key = outboundOwn ? s.kTx.data() : s.kRx.data();
    const auto* prefix = outboundOwn ? s.pTx.data() : s.pRx.data();
    std::uint8_t nonce[12];
    std::memcpy(nonce, prefix, 4);
    wire::put64(nonce + 4, seq);

    out = {};
    const bool ok = crypto_->aes256GcmDecrypt(key, nonce, ByteSpan(frame.data, kHeaderSize),
                                              ByteSpan(frame.data + kHeaderSize, ctLen),
                                              frame.data + kHeaderSize + ctLen, out.plaintext.data());
    secureZero(nonce, sizeof(nonce));
    if (!ok) {
        secureZero(out.plaintext.data(), out.plaintext.size());
        reject(RejectReason::AuthFailure, &SecurityDiagnostics::authFailures);
        return Status::SecurityUnavailable;
    }
    out.source = src;
    out.destination = dst;
    out.type = type;
    out.flags = flags;
    out.sessionId = sid;
    out.sequence = seq;
    out.size = ctLen;
    out.auth = {src, sid, keys_.aclRevision, true};
    return Status::Ok;
}

Status SecuritySessionManager::open(NodeId expectedPeer, ByteSpan frame, VerifiedMessage& out) {
    out = {};
    if (!begun_) return Status::NotConfigured;
    Peer* p = find(expectedPeer);
    if (!p) { reject(RejectReason::UnknownPeer); return Status::MissingPeer; }
    const Status s = decryptData(*p, p->session, frame, out, false);
    if (s != Status::Ok) return s;
    // Commit replay state strictly AFTER AES-256-GCM tag authentication succeeded.
    replayCommit(p->session, out.sequence);
    ++diag_.openedFrames;
    return Status::Ok;
}

Status SecuritySessionManager::parseUntrustedSourceHint(ByteSpan frame, NodeId& source) const {
    source = 0;
    if (!frame.data || frame.size < 8 || frame.size > kFrameMax) return Status::Invalid;
    const std::uint8_t ver = frame.data[0];
    const std::uint8_t t = frame.data[1];
    if (ver != kProtocolVersion) return Status::Invalid;
    const NodeId src = wire::get16(frame.data + 4);
    const NodeId dst = wire::get16(frame.data + 6);
    if (!validNodeId(src) || !validNodeId(dst) || src == dst) return Status::Invalid;
    if (validMessageType(t)) {
        NodeId s2 = 0, d2 = 0; MessageType mt{}; std::uint16_t fl = 0, cl = 0; std::uint64_t si = 0, sq = 0;
        if (!validateDataHeader(frame.data, frame.size, s2, d2, mt, fl, si, sq, cl)) return Status::Invalid;
    } else if (t == std::uint8_t(HandshakeType::HS_INIT)) {
        if (frame.size != kHsInitSize) return Status::Invalid;
    } else if (t == std::uint8_t(HandshakeType::HS_RESP)) {
        if (frame.size != kHsRespSize) return Status::Invalid;
    } else if (t == std::uint8_t(HandshakeType::HS_CONFIRM)) {
        if (frame.size != kHsConfirmSize) return Status::Invalid;
    } else if (t == std::uint8_t(ControlPlaneType::POLICY_KEY_CALLOUT)) {
        if (frame.size != kCalloutSize) return Status::Invalid;
    } else if (t == std::uint8_t(ControlPlaneType::POLICY_SIGNED_UPDATE)) {
        if (frame.size < kUpdateFixed + kMacSize) return Status::Invalid;
        const std::size_t g = frame.data[41];
        if (g > kMaxGrantsPerFrame || frame.size != kUpdateFixed + g * kGrantSize + kMacSize) return Status::Invalid;
    } else if (t == std::uint8_t(ControlPlaneType::POLICY_APPLIED_ACK)) {
        if (frame.size != kAppliedAckSize) return Status::Invalid;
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
    Peer* p = find(expectedPeer);
    if (!p) return Status::MissingPeer;
    const std::uint8_t t = frame.data[1];

    if (validMessageType(t)) {
        VerifiedMessage msg{};
        const Status s = decryptData(*p, p->session, frame, msg, outbound);
        if (s != Status::Ok) return s;
        out.cls = FrameClass::Data;
        out.type = msg.type;
        out.source = msg.source;
        out.destination = msg.destination;
        out.id = messageIdFor(msg.sessionId, msg.sequence);
        out.expectsAcknowledgement = (msg.flags & kFlagExpectsAck) != 0;
        out.recoveryProbe = (msg.flags & kFlagRecoveryProbe) != 0;
        out.securityControl = false;
        // Router-level authenticated ACK: HEARTBEAT + kFlagRouterAck + 4-byte MessageId.
        // router.cpp consumes this directly and never passes it to open(), so commit replay here.
        if (msg.type == MessageType::HEARTBEAT && (msg.flags & kFlagRouterAck) != 0) {
            if (msg.size != 4) return Status::Invalid;
            out.acknowledgementFor = wire::get32(msg.plaintext.data());
            if (out.acknowledgementFor == 0) return Status::Invalid;
            out.expectsAcknowledgement = false;
            if (!outbound) replayCommit(p->session, msg.sequence);
        }
        secureZero(msg.plaintext.data(), msg.plaintext.size());
        return Status::Ok;
    }

    // Handshake frames (unauthenticated externally for HS_INIT until MAC verifies).
    if (t == std::uint8_t(HandshakeType::HS_INIT) || t == std::uint8_t(HandshakeType::HS_RESP) ||
        t == std::uint8_t(HandshakeType::HS_CONFIRM)) {
        NodeId src = 0;
        if (parseUntrustedSourceHint(frame, src) != Status::Ok) return Status::Invalid;
        const NodeId dst = wire::get16(frame.data + 6);
        const NodeId expSrc = outbound ? keys_.local : p->id;
        const NodeId expDst = outbound ? p->id : keys_.local;
        if (src != expSrc || dst != expDst) return Status::SecurityUnavailable;
        if (t == std::uint8_t(HandshakeType::HS_INIT)) {
            std::uint8_t expectedMac[32]{};
            if (!computeInitMac(*p, frame.data, src, dst, expectedMac)) return Status::SecurityUnavailable;
            const bool ok = constantTimeEqual(expectedMac, frame.data + 40, 32);
            secureZero(expectedMac, sizeof(expectedMac));
            if (!ok) {
                if (!outbound) reject(RejectReason::AuthFailure, &SecurityDiagnostics::authFailures);
                return Status::SecurityUnavailable;
            }
        }
        // Note: HS_RESP / HS_CONFIRM are fully verified inside consumeHandshake() using derived keys.
        out.cls = FrameClass::Handshake;
        out.id = fnv1aNonZero(frame.data, frame.size);
        out.securityControl = true;
        out.source = src;
        out.destination = dst;
        return Status::Ok;
    }

    // Policy control frames: authenticate HMAC-SHA256 before routing to control plane.
    if (t == std::uint8_t(ControlPlaneType::POLICY_KEY_CALLOUT)) {
        PolicyCalloutFrame f{};
        const NodeId expSrc = outbound ? keys_.local : expectedPeer;
        const Status s = verifyCallout(expSrc, frame, f);
        if (s != Status::Ok) return s;
        if ((outbound && f.authority != expectedPeer) || (!outbound && f.authority != keys_.local)) {
            return Status::SecurityUnavailable;
        }
        out.cls = FrameClass::PolicyControl;
        out.id = fnv1aNonZero(frame.data, frame.size);
        out.securityControl = true;
        out.source = f.target;
        out.destination = f.authority;
        return Status::Ok;
    }
    if (t == std::uint8_t(ControlPlaneType::POLICY_SIGNED_UPDATE)) {
        PolicyUpdateFrame f{};
        const NodeId expSrc = outbound ? keys_.local : expectedPeer;
        const Status s = verifyPolicyUpdate(expSrc, frame, f);
        if (s != Status::Ok) return s;
        if ((outbound && f.target != expectedPeer) || (!outbound && f.target != keys_.local)) {
            return Status::SecurityUnavailable;
        }
        out.cls = FrameClass::PolicyControl;
        out.id = fnv1aNonZero(frame.data, frame.size);
        out.securityControl = true;
        out.source = f.authority;
        out.destination = f.target;
        return Status::Ok;
    }
    if (t == std::uint8_t(ControlPlaneType::POLICY_APPLIED_ACK)) {
        PolicyAckFrame f{};
        const NodeId expSrc = outbound ? keys_.local : expectedPeer;
        const Status s = verifyAppliedAck(expSrc, frame, f);
        if (s != Status::Ok) return s;
        if ((outbound && f.authority != expectedPeer) || (!outbound && f.authority != keys_.local)) {
            return Status::SecurityUnavailable;
        }
        out.cls = FrameClass::PolicyControl;
        out.id = fnv1aNonZero(frame.data, frame.size);
        out.securityControl = true;
        out.source = f.target;
        out.destination = f.authority;
        return Status::Ok;
    }
    return Status::Invalid;
}

bool SecuritySessionManager::ready(NodeId peer) const {
    if (!begun_) return false;
    const Peer* p = find(peer);
    return p && p->session.active;
}

bool SecuritySessionManager::peerKeyFingerprint(NodeId peer, Fingerprint& out) const {
    out = {};
    if (!begun_) return false;
    const Peer* p = find(peer);
    if (!p || !p->session.active) return false;
    out = p->fp;
    return true;
}

bool SecuritySessionManager::authorise(const AuthContext& ctx, ResourceId resource, Action action) const {
    if (!begun_ || !ctx.authenticated || !validNodeId(ctx.peer) || resource == 0 ||
        resourceOwner(resource) != keys_.local || unsigned(action) < 1 || unsigned(action) > 5) {
        return false;
    }
    const Peer* p = find(ctx.peer);
    if (!p || !p->session.active || p->session.id != ctx.sessionId) return false;
    const std::uint16_t bit = kActionMask(action);
    for (std::size_t i = 0; i < keys_.aclCount; ++i) {
        const auto& r = keys_.acl[i];
        if (r.peer == ctx.peer && r.resource == resource && (r.actions & bit) != 0) return true;
    }
    return false;
}

Status SecuritySessionManager::updateAcl(std::uint32_t revision, const AclRule* rules, std::size_t count) {
    if (!begun_) return Status::NotConfigured;
    if (revision <= keys_.aclRevision || count > kMaxAclRules || (count && !rules)) return Status::Invalid;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& r = rules[i];
        if (!find(r.peer) || r.resource == 0 || resourceOwner(r.resource) != keys_.local ||
            (r.actions & ~kAllActionsMask) != 0) {
            return Status::Invalid;
        }
    }
    keys_.acl = {};
    for (std::size_t i = 0; i < count; ++i) keys_.acl[i] = rules[i];
    keys_.aclCount = count;
    keys_.aclRevision = revision;
    return Status::Ok;
}

void SecuritySessionManager::invalidateSession(NodeId peer) {
    if (Peer* p = find(peer)) {
        wipeSession(p->session);
        wipePending(p->pending);
    }
}

void SecuritySessionManager::invalidateAllSessions() {
    for (std::size_t i = 0; i < keys_.peerCount; ++i) {
        wipeSession(peers_[i].session);
        wipePending(peers_[i].pending);
    }
}

bool SecuritySessionManager::sessionInfo(NodeId peer, std::uint64_t& sessionId, std::uint64_t& txSeq,
                                         std::uint64_t& rxMax) const {
    const Peer* p = find(peer);
    if (!p || !p->session.active) return false;
    sessionId = p->session.id;
    txSeq = p->session.txSeq;
    rxMax = p->session.rxMax;
    return true;
}

bool SecuritySessionManager::controlKey(NodeId authority, NodeId target, std::uint8_t out[32]) const {
    if (authority == keys_.local && target == keys_.local) {
        // Local self-authority key (e.g. UNO Q / authority node verifying a signed self-update).
        // Never accepted for wire frames because parseUntrustedSourceHint requires src != dst.
        std::uint8_t ikm[32]{};
        for (std::size_t i = 0; i < keys_.peerCount; ++i) {
            for (std::size_t j = 0; j < 32; ++j) ikm[j] ^= peers_[i].psk[j];
        }
        static constexpr char kSelfSalt[] = "ELEC520-CTRL-SELF-V1";
        std::uint8_t info[19 + 2 + 32];
        std::memcpy(info, "ELEC520-SELF-POLICY", 19);
        wire::put16(info + 19, keys_.local);
        std::memcpy(info + 21, keys_.localFingerprint.data(), 32);
        const bool ok = hkdfSha256(*crypto_, ByteSpan(reinterpret_cast<const std::uint8_t*>(kSelfSalt), 20),
                                   ByteSpan(ikm, 32), ByteSpan(info, sizeof(info)), out, 32);
        secureZero(ikm, sizeof(ikm));
        secureZero(info, sizeof(info));
        return ok;
    }
    const NodeId other = (authority == keys_.local) ? target : authority;
    if (other == keys_.local || (authority != keys_.local && target != keys_.local)) return false;
    const Peer* p = find(other);
    if (!p) return false;
    static constexpr char kSalt[] = "ELEC520-CTRL-V1";
    std::uint8_t info[19 + 4];
    std::memcpy(info, "ELEC520-POLICY-CTRL", 19);
    wire::put16(info + 19, authority);
    wire::put16(info + 21, target);
    const bool ok = hkdfSha256(*crypto_, ByteSpan(reinterpret_cast<const std::uint8_t*>(kSalt), 15),
                               ByteSpan(p->psk), ByteSpan(info, sizeof(info)), out, 32);
    secureZero(info, sizeof(info));
    return ok;
}

bool SecuritySessionManager::controlMac(NodeId authority, NodeId target, const char* label,
                                        const std::uint8_t* data, std::size_t n, std::uint8_t out[32]) const {
    std::uint8_t kCtrl[32]{};
    if (!controlKey(authority, target, kCtrl)) return false;
    const std::size_t lLen = std::strlen(label);
    std::uint8_t buf[32 + kFrameMax];
    if (lLen + n > sizeof(buf)) { secureZero(kCtrl, sizeof(kCtrl)); return false; }
    std::memcpy(buf, label, lLen);
    std::memcpy(buf + lLen, data, n);
    const bool ok = crypto_->hmacSha256(ByteSpan(kCtrl, 32), ByteSpan(buf, lLen + n), out);
    secureZero(kCtrl, sizeof(kCtrl));
    secureZero(buf, sizeof(buf));
    return ok;
}

Status SecuritySessionManager::buildCallout(const PolicyCalloutFrame& f, Frame& out) {
    out = {};
    if (!begun_) return Status::NotConfigured;
    if (f.target != keys_.local || !validNodeId(f.authority) || f.requestId == 0 ||
        !nonzero(f.targetBoot) || !nonzero(f.fingerprint)) return Status::Invalid;
    auto* b = out.bytes.data();
    b[0] = kProtocolVersion;
    b[1] = std::uint8_t(ControlPlaneType::POLICY_KEY_CALLOUT);
    wire::put16(b + 2, 0);
    wire::put16(b + 4, f.target);
    wire::put16(b + 6, f.authority);
    wire::put64(b + 8, f.requestId);
    std::memcpy(b + 16, f.targetBoot.data(), 16);
    std::memcpy(b + 32, f.fingerprint.data(), 32);
    if (!controlMac(f.authority, f.target, "ELEC520-POLICY-CALLOUT-V1", b, 64, b + 64)) {
        return Status::SecurityUnavailable;
    }
    out.size = kCalloutSize;
    return Status::Ok;
}

Status SecuritySessionManager::verifyCallout(NodeId expectedSource, ByteSpan frame, PolicyCalloutFrame& out) {
    out = {};
    if (!begun_) return Status::NotConfigured;
    if (!frame.data || frame.size != kCalloutSize) return Status::Invalid;
    const auto* b = frame.data;
    if (b[0] != kProtocolVersion || b[1] != std::uint8_t(ControlPlaneType::POLICY_KEY_CALLOUT) ||
        wire::get16(b + 2) != 0) return Status::Invalid;
    const NodeId src = wire::get16(b + 4), dst = wire::get16(b + 6);
    if (src != expectedSource || !validNodeId(dst)) return Status::SecurityUnavailable;
    std::uint8_t mac[32]{};
    if (!controlMac(dst, src, "ELEC520-POLICY-CALLOUT-V1", b, 64, mac)) return Status::SecurityUnavailable;
    const bool ok = constantTimeEqual(mac, b + 64, 32);
    secureZero(mac, sizeof(mac));
    if (!ok) return Status::SecurityUnavailable;
    out.target = src;
    out.authority = dst;
    out.requestId = wire::get64(b + 8);
    std::memcpy(out.targetBoot.data(), b + 16, 16);
    std::memcpy(out.fingerprint.data(), b + 32, 32);
    if (!out.requestId || !nonzero(out.targetBoot) || !nonzero(out.fingerprint)) return Status::Invalid;
    return Status::Ok;
}

Status SecuritySessionManager::buildPolicyUpdate(const PolicyUpdateFrame& f, Frame& out) {
    out = {};
    if (!begun_) return Status::NotConfigured;
    if (f.authority != keys_.local || !validNodeId(f.target) || !nonzero(f.targetBoot) || !f.revision ||
        f.grantCount > kMaxGrantsPerFrame || (f.quarantine && f.grantCount != 0)) return Status::Invalid;
    auto* b = out.bytes.data();
    b[0] = kProtocolVersion;
    b[1] = std::uint8_t(ControlPlaneType::POLICY_SIGNED_UPDATE);
    wire::put16(b + 2, 0);
    wire::put16(b + 4, f.authority);
    wire::put16(b + 6, f.target);
    std::memcpy(b + 8, f.targetBoot.data(), 16);
    wire::put64(b + 24, f.revision);
    wire::put64(b + 32, f.requestId);
    b[40] = f.quarantine ? 1 : 0;
    b[41] = std::uint8_t(f.grantCount);
    std::size_t pos = kUpdateFixed;
    for (std::size_t i = 0; i < f.grantCount; ++i) {
        const auto& g = f.grants[i];
        if (!validNodeId(g.peer) || !g.leaseMs || !nonzero(g.fingerprint)) return Status::Invalid;
        wire::put16(b + pos, g.peer); pos += 2;
        wire::put32(b + pos, g.leaseMs); pos += 4;
        std::memcpy(b + pos, g.fingerprint.data(), 32); pos += 32;
    }
    if (!controlMac(f.authority, f.target, "ELEC520-POLICY-UPDATE-V1", b, pos, b + pos)) {
        return Status::SecurityUnavailable;
    }
    out.size = pos + kMacSize;
    return Status::Ok;
}

Status SecuritySessionManager::verifyPolicyUpdate(NodeId expectedSource, ByteSpan frame, PolicyUpdateFrame& out) {
    out = {};
    if (!begun_) return Status::NotConfigured;
    if (!frame.data || frame.size < kUpdateFixed + kMacSize || frame.size > kFrameMax) return Status::Invalid;
    const auto* b = frame.data;
    if (b[0] != kProtocolVersion || b[1] != std::uint8_t(ControlPlaneType::POLICY_SIGNED_UPDATE) ||
        wire::get16(b + 2) != 0) return Status::Invalid;
    const std::size_t grants = b[41];
    if (grants > kMaxGrantsPerFrame || frame.size != kUpdateFixed + grants * kGrantSize + kMacSize) return Status::Invalid;
    const NodeId src = wire::get16(b + 4), dst = wire::get16(b + 6);
    if (src != expectedSource || !validNodeId(dst)) return Status::SecurityUnavailable;

    const std::size_t bodyLen = kUpdateFixed + grants * kGrantSize;
    std::uint8_t mac[32]{};
    if (!controlMac(src, dst, "ELEC520-POLICY-UPDATE-V1", b, bodyLen, mac)) return Status::SecurityUnavailable;
    const bool ok = constantTimeEqual(mac, b + bodyLen, 32);
    secureZero(mac, sizeof(mac));
    if (!ok) return Status::SecurityUnavailable;

    out.authority = src;
    out.target = dst;
    std::memcpy(out.targetBoot.data(), b + 8, 16);
    out.revision = wire::get64(b + 24);
    out.requestId = wire::get64(b + 32);
    if (b[40] > 1) return Status::Invalid;
    out.quarantine = (b[40] == 1);
    out.grantCount = grants;
    std::size_t pos = kUpdateFixed;
    for (std::size_t i = 0; i < grants; ++i) {
        out.grants[i].peer = wire::get16(b + pos); pos += 2;
        out.grants[i].leaseMs = wire::get32(b + pos); pos += 4;
        std::memcpy(out.grants[i].fingerprint.data(), b + pos, 32); pos += 32;
    }
    return Status::Ok;
}

Status SecuritySessionManager::buildAppliedAck(const PolicyAckFrame& f, Frame& out) {
    out = {};
    if (!begun_) return Status::NotConfigured;
    if (f.target != keys_.local || !validNodeId(f.authority) || !nonzero(f.targetBoot) || !f.revision) {
        return Status::Invalid;
    }
    auto* b = out.bytes.data();
    b[0] = kProtocolVersion;
    b[1] = std::uint8_t(ControlPlaneType::POLICY_APPLIED_ACK);
    wire::put16(b + 2, 0);
    wire::put16(b + 4, f.target);
    wire::put16(b + 6, f.authority);
    std::memcpy(b + 8, f.targetBoot.data(), 16);
    wire::put64(b + 24, f.revision);
    if (!controlMac(f.authority, f.target, "ELEC520-POLICY-ACK-V1", b, 32, b + 32)) {
        return Status::SecurityUnavailable;
    }
    out.size = kAppliedAckSize;
    return Status::Ok;
}

Status SecuritySessionManager::verifyAppliedAck(NodeId expectedSource, ByteSpan frame, PolicyAckFrame& out) {
    out = {};
    if (!begun_) return Status::NotConfigured;
    if (!frame.data || frame.size != kAppliedAckSize) return Status::Invalid;
    const auto* b = frame.data;
    if (b[0] != kProtocolVersion || b[1] != std::uint8_t(ControlPlaneType::POLICY_APPLIED_ACK) ||
        wire::get16(b + 2) != 0) return Status::Invalid;
    const NodeId src = wire::get16(b + 4), dst = wire::get16(b + 6);
    if (src != expectedSource || !validNodeId(dst)) return Status::SecurityUnavailable;
    std::uint8_t mac[32]{};
    if (!controlMac(dst, src, "ELEC520-POLICY-ACK-V1", b, 32, mac)) return Status::SecurityUnavailable;
    const bool ok = constantTimeEqual(mac, b + 32, 32);
    secureZero(mac, sizeof(mac));
    if (!ok) return Status::SecurityUnavailable;
    out.target = src;
    out.authority = dst;
    std::memcpy(out.targetBoot.data(), b + 8, 16);
    out.revision = wire::get64(b + 24);
    if (!out.revision || !nonzero(out.targetBoot)) return Status::Invalid;
    return Status::Ok;
}

}  // namespace home::m05
