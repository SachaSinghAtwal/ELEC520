// Keep radio transactions and radio state explicit. Bench margin note from Liam.
#include "home/ra02.hpp"
#if defined(HOME_RADIOLIB_ENABLED)
#include "home/ra02_radiolib_hal.hpp"
#include <modules/SX127x/SX1278.h>
#include <new>
#if RADIOLIB_VERSION != ((7UL<<24)|(8UL<<16)|(1UL<<8))
#error "RA-02 backend is pinned to RadioLib 7.8.1"
#endif
namespace home {
Ra02RadioHal* makeIdfRa02Hal(const Ra02Pins&);
struct RadioLibRa02Radio::Impl {
    Ra02RadioHal* hal;bool owns;Module module;SX1278 radio;
    Impl(Ra02RadioHal* h,bool o,const Ra02Pins& p):hal(h),owns(o),module(h,p.cs,RADIOLIB_NC,p.reset,RADIOLIB_NC),radio(&module){}
    ~Impl(){hal->term();if(owns)delete hal;}
    Status result(int16_t s)const{return s==RADIOLIB_ERR_NONE && hal->healthy()?Status::Ok:Status::Unavailable;}
};
RadioLibRa02Radio::~RadioLibRa02Radio(){shutdown();}
Status RadioLibRa02Radio::begin(const Ra02Pins& pins,const LoRaConfig& c){
    if(impl_)return Status::Busy;
    if(validate(pins)!=Status::Ok || validate(c)!=Status::Ok)return Status::Invalid;
    if(c.frequencyHz<410000000 || c.frequencyHz>525000000 || c.powerDbm<2 || c.powerDbm>17 || !c.explicitHeader || !c.crc)return Status::Unsupported;
    auto hal=providedHal_?providedHal_:makeIdfRa02Hal(pins);if(!hal)return Status::NotConfigured;
    impl_=new(std::nothrow)Impl(hal,!providedHal_,pins);
    if(!impl_){if(!providedHal_)delete hal;return Status::Unavailable;}
    ConfigLoRa_t cfg;cfg.frequency=c.frequencyHz/1000000.0f;cfg.bandwidth=c.bandwidthHz/1000.0f;
    cfg.spreadingFactor=c.spreadingFactor;cfg.codingRate=c.codingRate+4;cfg.power=c.powerDbm;cfg.preambleLength=c.preambleSymbols;
    cfg.syncWord=RADIOLIB_LORA_SYNC_WORD_PRIVATE; // network discriminator, never authentication
    auto s=impl_->result(impl_->radio.begin(cfg));
    if(s==Status::Ok)s=impl_->result(impl_->radio.setCRC(true));
    if(s==Status::Ok)s=impl_->result(impl_->radio.explicitHeader());
    if(s==Status::Ok)s=impl_->result(impl_->radio.forceLDRO(c.lowDataRateOptimize));
    if(s!=Status::Ok)shutdown();return s;
}
Status RadioLibRa02Radio::startReceive(){return impl_?impl_->result(impl_->radio.startReceive()):Status::NotConfigured;}
Status RadioLibRa02Radio::startTransmit(const Frame& f){
    if(!impl_)return Status::NotConfigured;
    if(!f.size || f.size>kFrameMax)return Status::Invalid;
    return impl_->result(impl_->radio.startTransmit(f.bytes.data(),f.size));
}
Status RadioLibRa02Radio::poll(bool& tx,bool& rx,bool& crc){
    tx=rx=crc=false;if(!impl_)return Status::NotConfigured;
    auto flags=impl_->radio.getIrqFlags();
    tx=(flags&RADIOLIB_SX127X_CLEAR_IRQ_FLAG_TX_DONE)!=0;
    rx=(flags&RADIOLIB_SX127X_CLEAR_IRQ_FLAG_RX_DONE)!=0;
    crc=(flags&RADIOLIB_SX127X_CLEAR_IRQ_FLAG_PAYLOAD_CRC_ERROR)!=0;
    return impl_->hal->healthy()?Status::Ok:Status::Unavailable;
}
Status RadioLibRa02Radio::read(Frame& f){
    f.size=0;if(!impl_)return Status::NotConfigured;
    auto n=impl_->radio.getPacketLength();if(!n || n>kFrameMax)return Status::Invalid;
    auto s=impl_->result(impl_->radio.readData(f.bytes.data(),n));if(s==Status::Ok)f.size=n;return s;
}
Status RadioLibRa02Radio::standby(){return impl_?impl_->result(impl_->radio.finishTransmit()):Status::NotConfigured;}
void RadioLibRa02Radio::shutdown(){if(impl_){impl_->radio.sleep();delete impl_;impl_=nullptr;}}
}
#else
namespace home {
RadioLibRa02Radio::~RadioLibRa02Radio()=default;
Status RadioLibRa02Radio::begin(const Ra02Pins&,const LoRaConfig&){return Status::Unsupported;}
Status RadioLibRa02Radio::startReceive(){return Status::Unsupported;}
Status RadioLibRa02Radio::startTransmit(const Frame&){return Status::Unsupported;}
Status RadioLibRa02Radio::poll(bool&,bool&,bool&){return Status::Unsupported;}
Status RadioLibRa02Radio::read(Frame&){return Status::Unsupported;}
Status RadioLibRa02Radio::standby(){return Status::Unsupported;}
void RadioLibRa02Radio::shutdown(){}
}
#endif
