// Keep key handling and trust decisions at the security boundary. Bench margin note from Sacha.
#include "home/security_policy.hpp"
#include <algorithm>
#include <limits>
#ifdef ESP_PLATFORM
#include "nvs.h"
#include "nvs_flash.h"
#endif
namespace home::security {
template<class T> static bool nonzero(const T& x){return std::any_of(x.begin(),x.end(),[](auto b){return b!=0;});}
template<class T> static bool equal(const T& a,const T& b){std::uint8_t diff=0;for(std::size_t i=0;i<a.size();++i)diff|=a[i]^b[i];return diff==0;}
Status AuthorityRegistry::load(const RegistryEntry* entries,std::size_t n){
    ready_=false;size_=0;
    if(!entries || !n || n>entries_.size())return Status::Invalid;
    for(std::size_t i=0;i<n;++i){
        if(!entries[i].node || !nonzero(entries[i].fingerprint))return Status::Invalid;
        for(std::size_t j=0;j<i;++j)if(entries[j].node==entries[i].node || equal(entries[j].fingerprint,entries[i].fingerprint))return Status::Invalid;
    }
    std::copy_n(entries,n,entries_.begin());size_=n;ready_=true;return Status::Ok;
}
Status AuthorityRegistry::authorize(const KeyCallout& c,IKeyProofVerifier& v)const{
    if(!ready_)return Status::NotConfigured;
    if(!c.node || !c.requestId || !nonzero(c.nodeBoot) || !c.proof.size || c.proof.size>kFrameMax)return Status::Invalid;
    for(std::size_t i=0;i<size_;++i)if(entries_[i].node==c.node && entries_[i].enabled && equal(entries_[i].fingerprint,c.fingerprint))
        return v.verifyAndConsume(c)?Status::Ok:Status::SecurityUnavailable;
    return Status::SecurityUnavailable;
}
Status AuthorityRegistry::revoke(NodeId p){for(std::size_t i=0;i<size_;++i)if(entries_[i].node==p){entries_[i].enabled=false;return Status::Ok;}return Status::MissingPeer;}
Status NetworkPolicy::begin(){
    ready_=false;current_={};expires_={};
    if(!config_.local || !nonzero(config_.boot) || !config_.maxLeaseMs || config_.controlPeerCount>kPeersMax)return Status::Invalid;
    for(std::size_t i=0;i<config_.controlPeerCount;++i){if(!config_.controlPeers[i] || config_.controlPeers[i]==config_.local)return Status::Invalid;for(std::size_t j=0;j<i;++j)if(config_.controlPeers[i]==config_.controlPeers[j])return Status::Invalid;}
    if(!store_.load(revision_))return Status::Unavailable;
    lastTime_=clock_.now();observedTime_=lastTime_;timeFault_=false;ready_=true;return Status::Ok;
}
Status NetworkPolicy::applySignedUpdate(const Frame& frame){
    if(!ready_)return Status::NotConfigured;
    if(!frame.size || frame.size>kFrameMax)return Status::Invalid;
    PolicyUpdate next;auto s=verifier_.verify(frame,next);if(s!=Status::Ok)return s;
    auto now=clock_.now();
    if(timeFault_ || now<observedTime_){timeFault_=true;localQuarantine();return Status::Unavailable;}
    if(next.target!=config_.local || !equal(next.targetBoot,config_.boot) || !next.revision || next.revision<=revision_ || next.grantCount>kPeersMax || (next.quarantine && next.grantCount))return Status::Invalid;
    for(std::size_t i=0;i<next.grantCount;++i){auto& g=next.grants[i];
        if(!g.peer || g.peer==config_.local || !nonzero(g.fingerprint) || !g.leaseMs || g.leaseMs>config_.maxLeaseMs || next.leaseAnchorMs>now || next.leaseAnchorMs>std::numeric_limits<Millis>::max()-g.leaseMs)return Status::Invalid;
        if(now>=next.leaseAnchorMs+g.leaseMs)return Status::Expired;
        for(std::size_t j=0;j<i;++j)if(next.grants[j].peer==g.peer || equal(next.grants[j].fingerprint,g.fingerprint))return Status::Invalid;
    }
    if(!store_.save(next.revision)){localQuarantine();ready_=false;return Status::Unavailable;}
    current_=next;revision_=next.revision;lastTime_=now;observedTime_=now;
    for(std::size_t i=0;i<next.grantCount;++i)expires_[i]=next.leaseAnchorMs+next.grants[i].leaseMs;
    return Status::Ok;
}
bool NetworkPolicy::allows(NodeId peer,bool control)const{
    if(!ready_)return false;
    if(control){for(std::size_t i=0;i<config_.controlPeerCount;++i)if(config_.controlPeers[i]==peer)return true;return false;}
    auto now=clock_.now();if(now<observedTime_)timeFault_=true;else observedTime_=now;
    if(current_.quarantine || timeFault_ || now<lastTime_)return false;
    for(std::size_t i=0;i<current_.grantCount;++i)if(current_.grants[i].peer==peer && now<expires_[i])return true;
    return false;
}
bool NetworkPolicy::authorizedKey(NodeId p,const KeyFingerprint& key)const{
    if(!allows(p))return false;
    for(std::size_t i=0;i<current_.grantCount;++i)if(current_.grants[i].peer==p && equal(current_.grants[i].fingerprint,key))return true;
    return false;
}
void NetworkPolicy::localQuarantine(){current_={};expires_={};}
bool PolicySecureChannel::identityAllowed(NodeId p)const{KeyFingerprint key{};return base_.peerKeyFingerprint(p,key) && policy_.authorizedKey(p,key);}
Status PolicySecureChannel::inspectOutbound(NodeId p,const Frame& f,SecureMetadata& m){
    if(!base_.productionReady())return Status::SecurityUnavailable;
    auto s=base_.inspectOutbound(p,f,m);if(s!=Status::Ok)return s;
    return policy_.allows(p,m.securityControl) && (m.securityControl || (base_.ready(p) && identityAllowed(p)))?Status::Ok:Status::SecurityUnavailable;
}
Status PolicySecureChannel::inspectInbound(NodeId p,const Frame& f,SecureMetadata& m){
    if(!base_.productionReady())return Status::SecurityUnavailable;
    auto s=base_.inspectInbound(p,f,m);if(s!=Status::Ok)return s;
    return policy_.allows(p,m.securityControl) && (m.securityControl || (base_.ready(p) && identityAllowed(p)))?Status::Ok:Status::SecurityUnavailable;
}
bool PolicySecureChannel::peerKeyFingerprint(NodeId p,KeyFingerprint& k)const{return base_.peerKeyFingerprint(p,k);}
#ifdef ESP_PLATFORM
bool NvsPolicyRevisionStore::load(std::uint64_t& v){
    if(nvs_flash_init()!=ESP_OK)return false;
    nvs_handle_t h;if(nvs_open(namespace_,NVS_READWRITE,&h)!=ESP_OK)return false;
    v=0;auto s=nvs_get_u64(h,key_,&v);nvs_close(h);return s==ESP_OK || s==ESP_ERR_NVS_NOT_FOUND;
}
bool NvsPolicyRevisionStore::save(std::uint64_t v){
    nvs_handle_t h;if(nvs_open(namespace_,NVS_READWRITE,&h)!=ESP_OK)return false;
    auto s=nvs_set_u64(h,key_,v);if(s==ESP_OK)s=nvs_commit(h);nvs_close(h);return s==ESP_OK;
}
#else
bool NvsPolicyRevisionStore::load(std::uint64_t&){return false;}
bool NvsPolicyRevisionStore::save(std::uint64_t){return false;}
#endif
}
