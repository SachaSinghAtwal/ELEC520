// Keep radio transactions and radio state explicit. Bench margin note from Jamie.
#pragma once
#include "home/hal.hpp"
#include "home/transport.hpp"
namespace home {
struct LoRaConfig {
    bool approved=false; std::uint32_t frequencyHz=0, approvedMinHz=0, approvedMaxHz=0, bandwidthHz=0;
    std::uint8_t spreadingFactor=0, codingRate=0; // codingRate 1..4 means 4/5..4/8
    std::uint16_t preambleSymbols=8; bool explicitHeader=true, crc=true, lowDataRateOptimize=false;
    int powerDbm=0, approvedMaxPowerDbm=0;
    std::uint32_t dutyPartsPerMillion=0; Millis ackTimeoutMs=0;
};
Status validate(const LoRaConfig&);
Millis airtimeMs(const LoRaConfig&,std::size_t bytes);
// Atomic durable reservation with safe reboot rules. Persist before returning true;
// use trusted continuous time OR a conservative full-hold-on-boot guard. Unguarded uptime is unsafe.
struct IAirtimeLedger {
    virtual ~IAirtimeLedger()=default;
    virtual Status begin(){return trustedTime()?Status::Ok:Status::NotConfigured;}
    virtual bool trustedTime() const=0;
    virtual bool reserve(Millis now,Millis occupiedUntil)=0;
};
struct ILoRaDriver : ITransport {
    virtual Status configure(const LoRaConfig&)=0; // Must apply/validate actual modem and access policy.
    virtual bool canSubmit()const{return true;}
}; // Concrete radio/pins/driver deliberately unspecified.
class LoRaTransport final : public ITransport {
    LoRaConfig config_; IClock& clock_; ILoRaDriver* driver_; IAirtimeLedger* ledger_; bool running_=false;
public:
    LoRaTransport(LoRaConfig c,IClock& t,ILoRaDriver* d=nullptr,IAirtimeLedger* l=nullptr):config_(c),clock_(t),driver_(d),ledger_(l){}
    Status begin() override;
    bool available(NodeId p) const override;
    Status submit(const TxRecord&) override;
    void tick() override { if(running_) driver_->tick(); }
    bool pollReceived(RxRecord& r) override { return running_ && driver_->pollReceived(r); }
    bool pollOutcome(TxOutcome& r) override { return running_ && driver_->pollOutcome(r); }
    void shutdown() override { if(running_) driver_->shutdown(); running_=false; }
    TransportCounters counters() const override {return driver_?driver_->counters():TransportCounters{};}
    void cancelPeer(NodeId p) override {if(driver_)driver_->cancelPeer(p);}
};
}
