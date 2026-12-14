// Choose the next hop and respect room membership. Bench margin note from dillen.
#include "home/router.hpp"
#include "home/protocol.hpp"
#include <algorithm>
namespace home {
PeerHealth* Communications::health(NodeId p) { for(std::size_t i=0;i<config_.peerCount;++i) if(health_[i].peer==p) return &health_[i]; return nullptr; }
ITransport& Communications::transport(Route r) { return r==Route::Primary?deps_->primary:deps_->fallback; }
bool Communications::allowed(NodeId p,bool control)const{return deps_ && (!deps_->admission || deps_->admission->allows(p,control));}
void Communications::enforceAdmission(){
    for(std::size_t i=0;i<config_.peerCount;++i){
        auto peer=config_.peers[i];bool now=allowed(peer);std::array<std::uint8_t,32> key{};
        if(deps_->admission && config_.profile==Profile::Integrated)now=now && deps_->security.ready(peer) && deps_->security.peerKeyFingerprint(peer,key) && deps_->admission->allowsKey(peer,key);
        if(admitted_[i] && (!now || admittedKeys_[i]!=key)){deps_->primary.cancelPeer(peer);deps_->fallback.cancelPeer(peer);}
        admitted_[i]=now;admittedKeys_[i]=key;
    }
    for(auto& p:pending_)if(p.used && (!allowed(p.peer,p.securityControl) || (!p.securityControl && deps_->admission && !deps_->admission->allowsKey(p.peer,p.authenticatedKey)))){++stats_.securityRejected;finish(p,Status::Revoked);}
}
bool Communications::pollReceived(Received& r){while(received_.pop(r)){if(allowed(r.message.source))return true;++stats_.securityRejected;}return false;}
bool Communications::pollReceived(ReceivedSealed& r){
    while(controlReceived_.pop(r)) {if(allowed(r.peer,true))return true;++stats_.securityRejected;}
    while(sealedReceived_.pop(r)){if(allowed(r.peer,false) && (!deps_->admission || deps_->admission->allowsKey(r.peer,r.authenticatedKey)))return true;++stats_.securityRejected;}return false;
}
Route Communications::select(PeerHealth& h) {
    if(h.missed<3 && deps_->primary.available(h.peer)) return Route::Primary;
    h.missed=std::max(3u,h.missed);
    if(config_.fallbackAckMs && deps_->fallback.available(h.peer)) { h.state=LinkState::FALLBACK_ACTIVE; return Route::Fallback; }
    h.state=LinkState::ISOLATED; return Route::Primary;
}
Status Communications::begin(const CommsConfig& c,Dependencies& d) {
    if(running_) return Status::Busy;
    if(!c.local || !c.peerCount || c.peerCount>kPeersMax || !c.primaryAckMs || c.heartbeatMs<5000) return Status::Invalid;
    for(std::size_t i=0;i<c.peerCount;++i) {
        if(!c.peers[i] || c.peers[i]==c.local) return Status::Invalid;
        for(std::size_t j=0;j<i;++j) if(c.peers[j]==c.peers[i]) return Status::Invalid;
    }
    if(c.profile==Profile::Integrated && !d.security.productionReady()) return Status::SecurityUnavailable;
    if(c.requireAuthority && (!d.admission || c.profile!=Profile::Integrated))return Status::SecurityUnavailable;
#ifdef ESP_PLATFORM
    if(c.profile==Profile::HostMock) return Status::Unsupported;
#endif
    if(c.profile==Profile::Integrated && c.heartbeat) return Status::Unsupported; // Await approved probe protocol.
    config_=c; deps_=&d; pending_={}; seen_={}; seenPos_=0; received_.clear(); sealedReceived_.clear(); controlReceived_.clear(); results_.clear(); stats_={};
    admitted_={};admittedKeys_={};
    for(std::size_t i=0;i<c.peerCount;++i) { health_[i]={}; health_[i].peer=c.peers[i]; health_[i].nextProbe=d.clock.now()+c.heartbeatMs+(c.local*37u+c.peers[i]*17u)%251; }
    auto a=d.primary.begin(), b=d.fallback.begin();
    if(a!=Status::Ok && b!=Status::Ok) d.diagnostics.report("No transport available; local tick remains active");
    running_=true; resetStatistics(); return Status::Ok;
}
Status Communications::queue(const Message& m,Priority priority,Millis deadline,bool probe) {
    if(!running_) return Status::Stopped;
    if(!health(m.destination)) return Status::MissingPeer;
    if(m.source!=config_.local || !m.id || m.size>kPayloadMax || unsigned(priority)>unsigned(Priority::Control)) return Status::Invalid;
    if(deadline<=deps_->clock.now()) return Status::Expired;
    if(!allowed(m.destination) || !deps_->security.ready(m.destination)) return Status::SecurityUnavailable;
    std::size_t outstanding=results_.size();
    for(const auto& p:pending_) { if(p.used) ++outstanding; if(p.used && p.id==m.id && p.peer==m.destination) return Status::Invalid; }
    if(outstanding>=kQueueSize) return Status::Full;
    Frame sealed; auto s=deps_->security.seal(m,sealed); if(s!=Status::Ok) return s;
    if(!sealed.size || sealed.size>kFrameMax) return Status::Invalid;
    for(auto& p:pending_) if(!p.used) { p={}; p.used=true; p.peer=m.destination; p.id=m.id; p.frame=sealed; p.priority=priority; p.deadline=deadline; p.probe=probe; ++stats_.enqueued; return Status::Ok; }
    return Status::Full;
}
Status Communications::enqueue(NodeId peer,const Message& m,Priority p,Millis deadline) {
    // This revision transports only diagnostic request/response. Application types await contracts.
    if(config_.profile==Profile::Integrated) return Status::Unsupported;
    if(peer!=m.destination || m.kind!=Kind::Ping || m.id>=0x80000000u) return Status::Invalid;
    return queue(m,p,deadline,false);
}
Status Communications::enqueue(NodeId peer,const SealedMessage& m,Priority priority,Millis deadline) {
    if(!running_) return Status::Stopped;
    if(config_.profile!=Profile::Integrated) return Status::Unsupported;
    if(!health(peer)) return Status::MissingPeer;
    if(!m.id || !m.frame.size || m.frame.size>kFrameMax || unsigned(priority)>unsigned(Priority::Control)) return Status::Invalid;
    if(deadline<=deps_->clock.now()) return Status::Expired;
    if(!deps_->security.productionReady()) return Status::SecurityUnavailable;
    SecureMetadata info; auto s=deps_->security.inspectOutbound(peer,m.frame,info);
    if(s!=Status::Ok) return s;
    if(!allowed(peer,info.securityControl) || (!info.securityControl && !deps_->security.ready(peer)))return Status::SecurityUnavailable;
    std::array<std::uint8_t,32> key{};
    if(!info.securityControl && deps_->admission && (!deps_->security.peerKeyFingerprint(peer,key) || !deps_->admission->allowsKey(peer,key)))return Status::SecurityUnavailable;
    if(info.id!=m.id || (info.acknowledgementFor && info.expectsAcknowledgement)) return Status::Invalid;
    std::size_t count=results_.size();
    for(auto& p:pending_) {if(p.used) ++count;if(p.used && p.peer==peer && p.id==m.id) return Status::Invalid;}
    if(count>=kQueueSize) return Status::Full;
    if(config_.requireAuthority && !info.securityControl && count>=kQueueSize-2)return Status::Full;
    for(auto& p:pending_) if(!p.used) {
        p={};p.used=true;p.opaque=true;p.requireAck=info.expectsAcknowledgement;p.probe=info.recoveryProbe;p.securityControl=info.securityControl;p.peer=peer;p.id=m.id;p.frame=m.frame;p.priority=info.securityControl?Priority::Control:priority;p.deadline=deadline;
        p.authenticatedKey=key;
        ++stats_.enqueued;return Status::Ok;
    }
    return Status::Full;
}
void Communications::finish(Pending& p,Status s,DeliveryEvidence evidence) {
    DeliveryResult r{p.peer,p.id,s,p.route,s==Status::Ok?deps_->clock.now()-p.sentAt:0};
    r.evidence=evidence;
    if(!results_.push(r)) ++stats_.dropped;
    p.used=false;
}
void Communications::respond(const Message& m,Route route) {
    Message echo=m; echo.source=config_.local; echo.destination=m.source; echo.kind=Kind::Echo;
    Frame f; if(deps_->security.seal(echo,f)!=Status::Ok || !f.size || f.size>kFrameMax) {++stats_.dropped;return;}
    auto timeout=route==Route::Primary?config_.primaryAckMs:config_.fallbackAckMs;
    if(!timeout) {++stats_.dropped;return;}
    auto s=transport(route).submit({m.source,m.id,f,deps_->clock.now()+timeout});
    if(s==Status::Ok) ++stats_.transportAccepted; else ++stats_.dropped;
}
void Communications::receive(ITransport& t,Route route) {
    RxRecord rx; unsigned budget=kQueueSize;
    while(budget-- && t.pollReceived(rx)) {
        Message m;
        if(config_.profile==Profile::Integrated) {
            SecureMetadata info;
            if(!health(rx.peer) || !rx.frame.size || rx.frame.size>kFrameMax || !deps_->security.productionReady() ||
               deps_->security.inspectInbound(rx.peer,rx.frame,info)!=Status::Ok || !info.id || (info.acknowledgementFor && info.expectsAcknowledgement)) {++stats_.dropped;continue;}
            if(!allowed(rx.peer,info.securityControl) || (!info.securityControl && !deps_->security.ready(rx.peer))){++stats_.securityRejected;continue;}
            std::array<std::uint8_t,32> key{};
            if(!info.securityControl && deps_->admission && (!deps_->security.peerKeyFingerprint(rx.peer,key) || !deps_->admission->allowsKey(rx.peer,key))){++stats_.securityRejected;continue;}
            ++stats_.received;
            if(info.acknowledgementFor) {
                for(auto& p:pending_) if(p.used && p.opaque && p.requireAck && p.sent && p.peer==rx.peer && p.id==info.acknowledgementFor && deps_->clock.now()<p.deadline) {
                    ++stats_.acknowledged;
                    auto h=health(p.peer);h->lastRtt=deps_->clock.now()-p.sentAt;
                    if(p.probe && route==Route::Primary) {
                        if(!h->probes) h->firstProbe=deps_->clock.now();
                        ++h->probes;h->state=LinkState::RECOVERING;
                        if(h->probes>=3 && deps_->clock.now()-h->firstProbe>=10000) {h->missed=0;h->probes=0;h->state=LinkState::PRIMARY_HEALTHY;}
                    }
                    finish(p,Status::Ok,DeliveryEvidence::AuthenticatedAcknowledgement);break;
                }
                continue; // Never generate acknowledgements of acknowledgements.
            }
            bool duplicate=false;for(auto& seen:seen_) if(seen.peer==rx.peer && seen.id==info.id) duplicate=true;
            if(duplicate) ++stats_.duplicate;
            else if((info.securityControl?controlReceived_:sealedReceived_).push({rx.peer,info.id,rx.frame,route,info.securityControl,key})) seen_[seenPos_++%seen_.size()]={rx.peer,info.id,Kind::Ping};
            else ++stats_.dropped;
            continue; // Owner/Member 2 constructs any required sealed acknowledgement.
        }
        if(!health(rx.peer) || !allowed(rx.peer) || !rx.frame.size || rx.frame.size>kFrameMax || !deps_->security.ready(rx.peer) || deps_->security.open(rx.peer,rx.frame,m)!=Status::Ok ||
           m.source!=rx.peer || m.destination!=config_.local || !m.id || m.size>kPayloadMax) {++stats_.dropped;continue;}
        ++stats_.received;
        if(m.kind==Kind::Echo) {
            for(auto& p:pending_) if(p.used && p.sent && p.peer==m.source && p.id==m.id && deps_->clock.now()<p.deadline) {
                auto h=health(p.peer); ++stats_.acknowledged; h->lastRtt=deps_->clock.now()-p.sentAt;
                if(route==Route::Primary) {
                    if(h->missed>=3 || h->state==LinkState::RECOVERING || h->state==LinkState::ISOLATED) {
                        h->state=LinkState::RECOVERING;
                        if(!h->probes) h->firstProbe=deps_->clock.now();
                        ++h->probes;
                        if(h->probes>=3 && deps_->clock.now()-h->firstProbe>=10000) {h->missed=0;h->probes=0;h->state=LinkState::PRIMARY_HEALTHY;}
                    } else {h->missed=0;h->state=LinkState::PRIMARY_HEALTHY;}
                }
                finish(p,Status::Ok,DeliveryEvidence::DiagnosticEcho); break;
            }
            continue; // Never acknowledge acknowledgements.
        }
        if(m.kind!=Kind::Ping) {++stats_.dropped;continue;}
        bool duplicate=false; for(const auto& s:seen_) if(s.peer==m.source && s.id==m.id && s.kind==m.kind) duplicate=true;
        if(duplicate) ++stats_.duplicate; else {seen_[seenPos_++%seen_.size()]={m.source,m.id,m.kind}; if(!received_.push({m,route,false})) ++stats_.dropped;}
        respond(m,route); // Re-echo a retry so a lost response can recover; no owner execution here.
    }
    TxOutcome outcome; budget=kQueueSize;
    while(budget-- && t.pollOutcome(outcome)) {
        if(outcome.transmitOnly){if(outcome.success)++stats_.radioTransmitted;else ++stats_.dropped;}
        else if(!outcome.macOutcome) ++stats_.dropped;
        else if(outcome.success) ++stats_.macSuccess;
        else ++stats_.macFailure;
        for(auto& p:pending_) if(p.used && p.opaque && !p.requireAck && p.sent && p.peer==outcome.peer && p.id==outcome.id && p.route==route) {
            if(deps_->clock.now()>=p.deadline) finish(p,Status::OutcomeUnknown,outcome.macOutcome && outcome.success?DeliveryEvidence::MacSuccess:DeliveryEvidence::None);
            else if(outcome.transmitOnly && outcome.success) finish(p,Status::OutcomeUnknown,DeliveryEvidence::RadioTransmitted);
            else if(outcome.macOutcome && outcome.success) finish(p,Status::Ok,DeliveryEvidence::MacSuccess);
            else if(p.attempts>=3) finish(p,Status::OutcomeUnknown,DeliveryEvidence::MacFailure);
            else {p.sent=false;auto h=health(p.peer);if(route==Route::Primary) {++h->missed;if(h->missed>=3)h->state=LinkState::PRIMARY_DEGRADED;}}
            break;
        }
    }
}
void Communications::tick() {
    if(!running_) return;
    ++stats_.ticks; enforceAdmission();deps_->primary.tick(); deps_->fallback.tick();
    receive(deps_->primary,Route::Primary); receive(deps_->fallback,Route::Fallback);
    auto now=deps_->clock.now();
    for(auto& p:pending_) if(p.used) {
        if(now>=p.deadline) {finish(p,p.attempts?Status::OutcomeUnknown:Status::Expired);continue;}
        auto timeout=p.route==Route::Primary?config_.primaryAckMs:config_.fallbackAckMs;
        if(p.sent && now-p.sentAt>=timeout) {
            auto h=health(p.peer); if(p.route==Route::Primary) { ++h->missed; h->probes=0; if(h->missed>=3)h->state=LinkState::PRIMARY_DEGRADED; }
            p.sent=false;
            if(p.attempts>=3) {finish(p,Status::OutcomeUnknown);continue;}
        }
    }
    // Highest priority first, bounded work per tick; accepted frames remain owned until terminal result.
    for(int control=1;control>=0;--control) for(int priority=2;priority>=0;--priority) for(auto& p:pending_) if(p.used && !p.sent && int(p.priority)==priority && int(p.securityControl)==control) {
        auto h=health(p.peer); auto route=p.probe?Route::Primary:select(*h);
        if(!transport(route).available(p.peer)) continue;
        auto s=transport(route).submit({p.peer,p.id,p.frame,p.deadline,p.securityControl});
        if(s==Status::Ok) { if(p.attempts) ++stats_.retried; ++p.attempts; p.sent=true; p.sentAt=now; p.route=route; ++stats_.transportAccepted; }
        else if(s!=Status::Busy && s!=Status::Full && s!=Status::Unavailable && s!=Status::NotConfigured) finish(p,s);
    }
    if(config_.heartbeat) for(std::size_t i=0;i<config_.peerCount;++i) {
        auto& h=health_[i]; if(now<h.nextProbe) continue;
        h.nextProbe=now+config_.heartbeatMs+(config_.local*37u+h.peer*17u)%251;
        bool outstanding=false; for(auto& p:pending_) if(p.used && p.peer==h.peer && p.probe) outstanding=true;
        if(outstanding || !deps_->primary.available(h.peer)) continue;
        Message m; m.source=config_.local; m.destination=h.peer; m.id=nextProbeId_++;
        if(nextProbeId_<0x80000000u) nextProbeId_=0x80000000u;
        queue(m,Priority::Event,now+config_.primaryAckMs*3+1,true);
    }
}
bool Communications::getPeerHealth(NodeId p,PeerHealth& out) const { for(std::size_t i=0;i<config_.peerCount;++i) if(health_[i].peer==p) {out=health_[i];return true;} return false; }
Statistics Communications::getStatistics() const {
    auto s=stats_;
    if(deps_) {auto a=deps_->primary.counters(),b=deps_->fallback.counters();s.submitted=a.submitted+b.submitted-baseline_.submitted;s.dropped+=a.dropped+b.dropped-baseline_.dropped;}
    return s;
}
void Communications::resetStatistics() {
    stats_={};baseline_={};
    if(deps_) {auto a=deps_->primary.counters(),b=deps_->fallback.counters();baseline_={a.submitted+b.submitted,a.dropped+b.dropped};}
}
void Communications::shutdown() {
    if(!running_) return;
    for(auto& p:pending_) if(p.used) finish(p,p.attempts?Status::OutcomeUnknown:Status::Stopped);
    deps_->primary.shutdown(); deps_->fallback.shutdown(); received_.clear(); sealedReceived_.clear(); controlReceived_.clear(); seen_={}; running_=false;
}
}
