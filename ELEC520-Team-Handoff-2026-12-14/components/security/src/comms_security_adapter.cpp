// Keep key handling and trust decisions at the security boundary. Bench margin note from Jamie.
#include "home/comms_security_adapter.hpp"
#include "home/crypto_adapter.hpp"
#include <cstring>

namespace home::m05 {

Status M05SecureChannel::seal(const Message& m, Frame& f) {
    if (!mgr_.productionReady()) return Status::SecurityUnavailable;
    if (m.source != mgr_.local() || !m.id || m.size > kPayloadMax || 4 + 1 + m.size > kMaxPlaintext) {
        return Status::Invalid;
    }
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

bool M05AdmissionPolicy::allowsKey(NodeId peer, const std::array<std::uint8_t, 32>& key) const {
    Fingerprint expected{};
    return mgr_.peerKeyFingerprint(peer, expected) && constantTimeEqual(expected.data(), key.data(), 32);
}

Status M05SecurityControlPlane::requestJoin(Communications& comms, Millis deadlineMs) {
    Frame joinReq{};
    const Status s = mgr_.buildJoinRequest(gatekeeperId_, joinReq);
    if (s != Status::Ok) return s;
    FrameInfo info{};
    if (mgr_.inspect(gatekeeperId_, ByteSpan(joinReq), true, info) != Status::Ok || info.id == 0) {
        return Status::SecurityUnavailable;
    }
    return comms.enqueue(gatekeeperId_, SealedMessage{info.id, joinReq}, Priority::Control, deadlineMs);
}

void M05SecurityControlPlane::tick(Communications& comms) {
    if (!mgr_.productionReady()) return;
    const Millis now = clock_.now();
    ReceivedSealed rx{};
    unsigned budget = kQueueSize;
    while (budget-- && comms.pollReceived(rx)) {
        if (!rx.frame.size) continue;
        if (!rx.securityControl) {
            (void)deferredApp_.push(rx);
            continue;
        }
        const std::uint8_t t = rx.frame.bytes[1];
        if (t == std::uint8_t(ControlPlaneType::JOIN_REQ) && keyBank_) {
            Frame resp{};
            bool allowed = false;
            NodeId joining = 0;
            if (mgr_.handleJoinRequest(*keyBank_, ByteSpan(rx.frame), resp, allowed, joining) == Status::Ok &&
                resp.size) {
                FrameInfo info{};
                if (mgr_.inspect(rx.peer, ByteSpan(resp), true, info) == Status::Ok && info.id != 0) {
                    (void)comms.enqueue(rx.peer, SealedMessage{info.id, resp}, Priority::Control, now + 4000);
                }
            }
        } else if (t == std::uint8_t(ControlPlaneType::JOIN_RESP)) {
            bool allowed = false;
            if (mgr_.consumeJoinResponse(rx.peer, ByteSpan(rx.frame), allowed) == Status::Ok) {
                joinAllowed_ = allowed;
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
