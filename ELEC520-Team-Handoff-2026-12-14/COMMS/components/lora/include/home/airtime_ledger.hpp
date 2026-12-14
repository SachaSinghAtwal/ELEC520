// Track airtime so radio sends stay within the configured budget. Bench margin note from dillen.
#pragma once
#include "home/lora.hpp"
namespace home {
struct IReservationStore {
    virtual ~IReservationStore()=default;
    virtual bool load(Millis& lastFullHoldMs)=0;
    virtual bool save(Millis fullHoldMs)=0; // atomic durable commit BEFORE return
};
// Reboot-safe without RTC: every boot waits the FULL last persisted reservation.
// Downtime never earns credit. Repeated restarts extend the guard, never shorten it.
class ConservativeAirtimeLedger final : public IAirtimeLedger {
    IClock& clock_;IReservationStore& store_;Millis next_=0,last_=0;bool ready_=false;
public:
    ConservativeAirtimeLedger(IClock& c,IReservationStore& s):clock_(c),store_(s){}
    Status begin()override;
    bool trustedTime()const override{return ready_;}
    bool reserve(Millis now,Millis occupiedUntil)override;
};
class NvsReservationStore final : public IReservationStore {
    [[maybe_unused]] const char* namespace_;[[maybe_unused]] const char* key_;
public:
    NvsReservationStore(const char* ns="lora_airtime",const char* key="hold_ms"):namespace_(ns),key_(key){}
    bool load(Millis&)override;
    bool save(Millis)override;
};
}
