// Keep radio transactions and radio state explicit. Bench margin note from Jamie.
#include "home/ra02.hpp"
#include <algorithm>
#include <limits>
namespace home {
Status validate(const Ra02Pins& p) {
    const int pins[]={p.sck,p.miso,p.mosi,p.cs,p.reset};
    for(unsigned i=0;i<5;++i){if(pins[i]<0 || pins[i]>63)return Status::Invalid;for(unsigned j=0;j<i;++j)if(pins[j]==pins[i])return Status::Invalid;}
    return p.spiHost==2 && p.spiClockHz>=100000 && p.spiClockHz<=8000000?Status::Ok:Status::Invalid;
}
bool Ra02Driver::known(NodeId p)const {for(std::size_t i=0;i<config_.peerCount;++i)if(config_.peers[i]==p)return true;return false;}
Status Ra02Driver::configure(const LoRaConfig& c) {
    if(running_)return Status::Busy;
    configured_=false;
    auto status=validate(c);if(status!=Status::Ok)return status;
    if(validate(config_.pins)!=Status::Ok || !config_.peerCount || config_.peerCount>kPeersMax || !config_.txMarginMs || config_.txMarginMs>5000)return Status::Invalid;
    for(std::size_t i=0;i<config_.peerCount;++i){if(!config_.peers[i])return Status::Invalid;for(std::size_t j=0;j<i;++j)if(config_.peers[i]==config_.peers[j])return Status::Invalid;}
    // RA-02 module band is narrower than the bare SX1278 IC. PA_BOOST 2..17 dBm.
    // Explicit headers allow variable bounded sealed frames. Reject unsupported mode instead of silently changing it.
    if(c.frequencyHz<410000000 || c.frequencyHz>525000000 || c.powerDbm<2 || c.powerDbm>17 || !c.explicitHeader || !c.crc)return Status::Unsupported;
    modem_=c;configured_=true;return Status::Ok;
}
Status Ra02Driver::begin() {
    if(running_)return Status::Busy;
    if(!configured_)return Status::NotConfigured;
    rx_.clear();outcomes_.clear();transmitting_=false;
    auto s=radio_.begin(config_.pins,modem_);if(s!=Status::Ok){radio_.shutdown();return s;}
    s=radio_.startReceive();if(s!=Status::Ok){radio_.shutdown();return s;}
    running_=true;return Status::Ok;
}
bool Ra02Driver::available(NodeId p)const{return running_ && known(p);}
Status Ra02Driver::submit(const TxRecord& r) {
    if(!running_)return Status::NotConfigured;
    if(!known(r.peer))return Status::MissingPeer;
    if(transmitting_)return Status::Busy;
    if(outcomes_.size()>=kQueueSize)return Status::Full;
    if(!r.frame.size || r.frame.size>kFrameMax || !r.id)return Status::Invalid;
    auto air=airtimeMs(modem_,r.frame.size),now=clock_.now();
    if(r.deadline<=now || air>r.deadline-now)return Status::Expired;
    if(now>std::numeric_limits<Millis>::max()-air-config_.txMarginMs)return Status::Invalid;
    auto s=radio_.standby();if(s!=Status::Ok)return s;
    s=radio_.startTransmit(r.frame);
    if(s!=Status::Ok){if(radio_.startReceive()!=Status::Ok)running_=false;return s;}
    current_=r;transmitting_=true;txLimit_=std::min(r.deadline,now+air+config_.txMarginMs);++counts_.submitted;return Status::Ok;
}
void Ra02Driver::complete(bool success) {
    // Raw LoRa TxDone means transmission completed, NOT that a peer received it.
    if(!outcomes_.push({current_.peer,current_.id,success,false,true}))++counts_.dropped;
    transmitting_=false;
    if(radio_.standby()!=Status::Ok || radio_.startReceive()!=Status::Ok)running_=false;
}
void Ra02Driver::tick() {
    if(!running_)return;
    bool tx=false,rx=false,crc=false;auto s=radio_.poll(tx,rx,crc);
    if(s!=Status::Ok){if(transmitting_)complete(false);else {++counts_.dropped;radio_.shutdown();running_=false;}return;}
    if(transmitting_){if(tx)complete(clock_.now()<current_.deadline);else if(clock_.now()>=txLimit_)complete(false);return;}
    if(!rx)return;
    Frame f;NodeId peer=0;
    if(crc || radio_.read(f)!=Status::Ok || !f.size || f.size>kFrameMax || resolver_.resolve(f,peer)!=Status::Ok || !known(peer) || !rx_.push({peer,f}))++counts_.dropped;
    if(radio_.standby()!=Status::Ok || radio_.startReceive()!=Status::Ok)running_=false;
}
void Ra02Driver::cancelPeer(NodeId p){if(transmitting_ && current_.peer==p)complete(false);}
void Ra02Driver::shutdown(){radio_.shutdown();running_=transmitting_=false;rx_.clear();outcomes_.clear();}
}
