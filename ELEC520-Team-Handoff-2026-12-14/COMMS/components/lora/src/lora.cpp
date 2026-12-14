// Keep radio transactions and radio state explicit. Bench margin note from dillen.
#include "home/lora.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace home {
Status validate(const LoRaConfig& c) {
    if(!c.approved) return Status::NotConfigured;
    if(!c.approvedMinHz || c.approvedMaxHz<c.approvedMinHz || c.frequencyHz<c.approvedMinHz || c.frequencyHz>c.approvedMaxHz ||
       (c.bandwidthHz!=125000 && c.bandwidthHz!=250000 && c.bandwidthHz!=500000) || c.spreadingFactor<7 || c.spreadingFactor>12 ||
       c.codingRate<1 || c.codingRate>4 || c.preambleSymbols<6 || c.powerDbm>c.approvedMaxPowerDbm ||
       !c.dutyPartsPerMillion || c.dutyPartsPerMillion>1000000 || !c.ackTimeoutMs) return Status::Invalid;
    const double symbolMs=1000.0*(1u<<c.spreadingFactor)/c.bandwidthHz;
    if(symbolMs>=16 && !c.lowDataRateOptimize) return Status::Invalid;
    return Status::Ok;
}
Millis airtimeMs(const LoRaConfig& c,std::size_t bytes) {
    if(validate(c)!=Status::Ok || !bytes || bytes>kFrameMax) return 0;
    const double sf=c.spreadingFactor;
    const double numerator=8.0*bytes-4*sf+28+(c.crc?16:0)-(c.explicitHeader?0:20);
    const double payload=8+std::max(0.0,std::ceil(numerator/(4*(sf-(c.lowDataRateOptimize?2:0))))*(c.codingRate+4));
    return Millis(std::ceil((c.preambleSymbols+4.25+payload)*(1u<<c.spreadingFactor)*1000.0/c.bandwidthHz));
}
Status LoRaTransport::begin() {
    auto s=validate(config_); if(s!=Status::Ok) return s;
    if(!driver_ || !ledger_) return Status::NotConfigured;
    s=ledger_->begin();if(s!=Status::Ok || !ledger_->trustedTime())return s==Status::Ok?Status::NotConfigured:s;
    s=driver_->configure(config_); if(s!=Status::Ok) return s;
    s=driver_->begin(); running_=s==Status::Ok; return s;
}
bool LoRaTransport::available(NodeId p) const { return running_ && ledger_->trustedTime() && driver_->available(p); }
Status LoRaTransport::submit(const TxRecord& r) {
    if(!available(r.peer)) return Status::NotConfigured;
    auto air=airtimeMs(config_,r.frame.size); if(!air) return Status::Invalid;
    auto now=clock_.now(); if(r.deadline<=now || air>r.deadline-now) return Status::Expired;
    if(!driver_->canSubmit())return Status::Busy;
    auto gap=(air*1000000+config_.dutyPartsPerMillion-1)/config_.dutyPartsPerMillion;
    if(now>std::numeric_limits<Millis>::max()-gap) return Status::Invalid;
    if(!ledger_->reserve(now,now+gap)) return Status::Busy;
    // Reservations are intentionally not refunded on ambiguous driver failures.
    return driver_->submit(r);
}
}
