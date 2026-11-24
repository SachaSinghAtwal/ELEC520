#include "home/comms_security_adapter.hpp"
#include "home/protocol.hpp"
#include <algorithm>
#include <cstring>

namespace home::m05 {

Status M05SecureChannel::seal(const Message& m, Frame& f) {
    if (!mgr_.productionReady()) return Status::SecurityUnavailable;
    if (m.source != mgr_.local() || !m.id || m.size > kPayloadMax) return Status::Invalid;
    // Diagnostic-only bridge (Profile::HostMock/LinkBench): carry 4-byte MessageId + kind + payload
    if (4 + 1 + m.size > kMaxPlaintext) return Status::Invalid;
    std::array<std::uint8_t, kMaxPlaintext> buf{};
    wire::put32(buf.data(), m.id);
    buf[4] = std::uint8_t(m.kind);
    if (m.size) std::memcpy(buf.data() + 5, m.payload.data(), m.size);
    return mgr_.seal(m.destination, MessageType::HEARTBEAT, 0, ByteSpan(buf.data(), 5 + m.size), f);
}

Status M05SecureChannel::open(NodeId expectedPeer, const Frame& f, Message& m) {
    m = {};
    VerifiedMessage vm{};
    const Status s = mgr_.open(expectedPeer, ByteSpan(f), vm);
    if (s != Status::Ok) return s;
    if (vm.type != MessageType::HEARTBEAT || vm.size < 5 || vm.size - 5 > kPayloadMax) return Status::Invalid;
    const std::uint8_t k = vm.plaintext[4];
    if (k < 1 || k > 3) return Status::Invalid;
    m.source = vm.source;
    m.destination = vm.destination;
    m.id = wire::get32(vm.plaintext.data());
    m.kind = Kind(k);
    m.size = vm.size - 5;
    if (m.size) std::memcpy(m.payload.data(), vm.plaintext.data() + 5, m.size);
    secureZero(vm.plaintext.data(), vm.plaintext.size());
    return Status::Ok;
}

Status M05SecureChannel::inspectOutbound(NodeId peer, const Frame& frame, SecureMetadata& meta) {
    meta = {};
    FrameInfo info{};
    const Status s = mgr_.inspect(peer, ByteSpan(frame), true, info);
    if (s != Status::Ok) return s;
    meta.id = info.id;
    meta.acknowledgementFor = info.acknowledgementFor;
    meta.expectsAcknowledgement = info.expectsAcknowledgement;
    meta.recoveryProbe = info.recoveryProbe;
    meta.securityControl = info.securityControl;
    return Status::Ok;
}

Status M05SecureChannel::inspectInbound(NodeId peer, const Frame& frame, SecureMetadata& meta) {
    meta = {};
    FrameInfo info{};
    const Status s = mgr_.inspect(peer, ByteSpan(frame), false, info);
    if (s != Status::Ok) return s;
    meta.id = info.id;
    meta.acknowledgementFor = info.acknowledgementFor;
    meta.expectsAcknowledgement = info.expectsAcknowledgement;
    meta.recoveryProbe = info.recoveryProbe;
    meta.securityControl = info.securityControl;
    return Status::Ok;
}

Status M05SecureChannel::sealApplicationFrame(NodeId peer, MessageType type, std::uint16_t flags,
                                              ByteSpan plaintext, SealedMessage& out) {
    out = {};
    const Status s = mgr_.seal(peer, type, flags, plaintext, out.frame);
    if (s != Status::Ok) return s;
    SecureMetadata meta{};
    const Status s2 = inspectOutbound(peer, out.frame, meta);
    if (s2 != Status::Ok || meta.id == 0) {
        out = {};
        return Status::SecurityUnavailable;
    }
    out.id = meta.id;
    return Status::Ok;
}

Status M05PolicyVerifier::issueCallout(Frame& outCallout, std::uint64_t& outRequestId) {
    outCallout = {};
    outRequestId = 0;
    if (!mgr_.productionReady()) return Status::NotConfigured;
    std::uint8_t rnd[8]{};
    if (!crypto_.randomBytes(rnd, 8)) return Status::SecurityUnavailable;
    std::uint64_t reqId = wire::get64(rnd);
    if (reqId == 0) reqId = 1;
    PolicyCalloutFrame f{};
    f.target = mgr_.local();
    f.authority = authorityId_;
    f.targetBoot = bootToken_;
    f.requestId = reqId;
    f.fingerprint = mgr_.localFingerprint();
    const Status s = mgr_.buildCallout(f, outCallout);
    if (s != Status::Ok) return s;
    const Millis now = clock_.now();
    challenges_[cursor_ % kMaxPendingChallenges] = {true, reqId, now};
    ++cursor_;
    lastRequestId_ = reqId;
    outRequestId = reqId;
    return Status::Ok;
}

Status M05PolicyVerifier::verify(const Frame& signedUpdate, home::security::PolicyUpdate& out) {
    out = {};
    PolicyUpdateFrame wire{};
    const Status s = mgr_.verifyPolicyUpdate(authorityId_, ByteSpan(signedUpdate), wire);
    if (s != Status::Ok) return s;
    if (wire.target != mgr_.local() || !constantTimeEqual(wire.targetBoot.data(), bootToken_.data(), 16)) {
        return Status::Invalid;
    }
    Millis anchor = 0;
    if (wire.requestId == 0) {
        // Emergency signed quarantine (grantCount == 0) does not need a live challenge.
        if (!wire.quarantine || wire.grantCount != 0) return Status::Invalid;
        anchor = clock_.now();
    } else {
        bool found = false;
        for (auto& c : challenges_) {
            if (c.used && c.requestId == wire.requestId) {
                anchor = c.issuedAt;
                c.used = false;  // consume atomically so replay cannot pass twice
                found = true;
                break;
            }
        }
        if (!found) return Status::SecurityUnavailable;
    }

    out.target = wire.target;
    out.targetBoot = wire.targetBoot;
    out.revision = wire.revision;
    out.leaseAnchorMs = anchor;
    out.quarantine = wire.quarantine;
    out.grantCount = wire.grantCount;
    for (std::size_t i = 0; i < wire.grantCount; ++i) {
        out.grants[i].peer = wire.grants[i].peer;
        out.grants[i].leaseMs = wire.grants[i].leaseMs;
        out.grants[i].fingerprint = wire.grants[i].fingerprint;
    }
    return Status::Ok;
}

bool M05KeyProofVerifier::verifyAndConsume(const home::security::KeyCallout& callout) {
    if (!mgr_.productionReady()) return false;
    PolicyCalloutFrame parsed{};
    if (mgr_.verifyCallout(callout.node, ByteSpan(callout.proof), parsed) != Status::Ok) return false;
    if (parsed.target != callout.node || parsed.authority != mgr_.local() ||
        parsed.requestId != callout.requestId ||
        !constantTimeEqual(parsed.targetBoot.data(), callout.nodeBoot.data(), 16) ||
        !constantTimeEqual(parsed.fingerprint.data(), callout.fingerprint.data(), 32)) {
        return false;
    }
    for (const auto& s : seen_) {
        if (s.node == callout.node && s.requestId == callout.requestId) return false;
    }
    seen_[pos_++ % seen_.size()] = {callout.node, callout.requestId};
    return true;
}

void M05SecurityControlPlane::enqueueControl(Communications& comms, NodeId peer, const Frame& f,
                                             Millis deadlineMs) {
    if (!f.size) return;
    FrameInfo info{};
    if (mgr_.inspect(peer, ByteSpan(f), true, info) != Status::Ok || info.id == 0) return;
    SealedMessage sm{};
    sm.id = info.id;
    sm.frame = f;
    (void)comms.enqueue(peer, sm, Priority::Control, deadlineMs);
}

Status M05SecurityControlPlane::requestPolicyRefresh(Communications& comms, Millis deadlineMs) {
    const Millis now = clock_.now();
    if (everCallout_ && now >= lastCalloutAt_ && (now - lastCalloutAt_) < 500) return Status::Busy;
    Frame callout{};
    std::uint64_t reqId = 0;
    const Status s = verifier_.issueCallout(callout, reqId);
    if (s != Status::Ok) return s;
    everCallout_ = true;
    lastCalloutAt_ = now;
    FrameInfo info{};
    if (mgr_.inspect(authorityId_, ByteSpan(callout), true, info) != Status::Ok || info.id == 0) {
        return Status::SecurityUnavailable;
    }
    SealedMessage sm{};
    sm.id = info.id;
    sm.frame = callout;
    return comms.enqueue(authorityId_, sm, Priority::Control, deadlineMs);
}

void M05SecurityControlPlane::tick(Communications& comms) {
    if (!mgr_.productionReady()) return;
    const Millis now = clock_.now();

    // 1. Handshake retransmissions / timeouts
    Frame txFrame{};
    NodeId txPeer = 0;
    while (mgr_.tick(txFrame, txPeer)) {
        enqueueControl(comms, txPeer, txFrame, now + 4000);
    }

    // 2. Drain inbound authenticated control records (handshake + policy frames)
    ReceivedSealed rx{};
    unsigned budget = kQueueSize;
    while (budget-- && comms.pollReceived(rx)) {
        if (!rx.frame.size) continue;
        if (!rx.securityControl) {
            (void)deferredApp_.push(rx);
            continue;
        }
        const std::uint8_t t = rx.frame.bytes[1];
        if (t == std::uint8_t(HandshakeType::HS_INIT) || t == std::uint8_t(HandshakeType::HS_RESP) ||
            t == std::uint8_t(HandshakeType::HS_CONFIRM)) {
            Frame reply{};
            bool hasReply = false;
            if (mgr_.consumeHandshake(rx.peer, ByteSpan(rx.frame), reply, hasReply) == Status::Ok && hasReply) {
                enqueueControl(comms, rx.peer, reply, now + 4000);
            }
        } else if (t == std::uint8_t(ControlPlaneType::POLICY_SIGNED_UPDATE)) {
            if (policy_.applySignedUpdate(rx.frame) == Status::Ok) {
                ++policiesApplied_;
                PolicyAckFrame ack{mgr_.local(), authorityId_, bootToken_, policy_.revision()};
                Frame ackFrame{};
                if (mgr_.buildAppliedAck(ack, ackFrame) == Status::Ok) {
                    enqueueControl(comms, authorityId_, ackFrame, now + 4000);
                }
            }
        } else if (t == std::uint8_t(ControlPlaneType::POLICY_APPLIED_ACK)) {
            PolicyAckFrame ack{};
            if (mgr_.verifyAppliedAck(rx.peer, ByteSpan(rx.frame), ack) == Status::Ok) {
                ++policyAcksReceived_;
                if (ack.revision > lastPolicyAckRevision_) lastPolicyAckRevision_ = ack.revision;
            }
        }
    }
}

bool M05SecurityControlPlane::pollAppReceived(Communications& comms, ReceivedSealed& out) {
    if (deferredApp_.pop(out)) return true;
    while (comms.pollReceived(out)) {
        if (!out.securityControl) return true;
    }
    return false;
}

}  // namespace home::m05
