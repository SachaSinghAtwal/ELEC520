// Track airtime so radio sends stay within the configured budget. Bench margin note from Sacha.
#include "home/airtime_ledger.hpp"
#include <limits>
#ifdef ESP_PLATFORM
#include "nvs.h"
#include "nvs_flash.h"
#endif
namespace home {
Status ConservativeAirtimeLedger::begin(){
    ready_=false;Millis guard=0;auto now=clock_.now();
    if(!store_.load(guard) || now>std::numeric_limits<Millis>::max()-guard)return Status::Unavailable;
    last_=now;next_=now+guard;ready_=true;return Status::Ok;
}
bool ConservativeAirtimeLedger::reserve(Millis now,Millis until){
    if(!ready_ || now<last_ || until<now){ready_=false;return false;}
    last_=now;if(now<next_)return false;
    if(!store_.save(until-now)){ready_=false;return false;}
    next_=until;return true;
}
#ifdef ESP_PLATFORM
bool NvsReservationStore::load(Millis& value){
    if(nvs_flash_init()!=ESP_OK)return false;
    nvs_handle_t h;if(nvs_open(namespace_,NVS_READWRITE,&h)!=ESP_OK)return false;
    std::uint64_t v=0;auto s=nvs_get_u64(h,key_,&v);nvs_close(h);
    if(s!=ESP_OK && s!=ESP_ERR_NVS_NOT_FOUND)return false;
    value=s==ESP_OK?v:0;return true;
}
bool NvsReservationStore::save(Millis value){
    nvs_handle_t h;if(nvs_open(namespace_,NVS_READWRITE,&h)!=ESP_OK)return false;
    auto s=nvs_set_u64(h,key_,value);if(s==ESP_OK)s=nvs_commit(h);nvs_close(h);return s==ESP_OK;
}
#else
bool NvsReservationStore::load(Millis&){return false;}
bool NvsReservationStore::save(Millis){return false;}
#endif
}
