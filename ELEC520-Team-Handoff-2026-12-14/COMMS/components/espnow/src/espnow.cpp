// Define how room peers exchange messages and track a live connection. Bench margin note from dillen.
#include "home/espnow.hpp"
#include <algorithm>
#include <cstring>
#ifdef ESP_PLATFORM
#include "esp_event.h"
#include "esp_idf_version.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(5,2,3)
#error "This adapter requires ESP-IDF v5.2.3; review callback API before changing the pin"
#endif
#endif
namespace home {
Status validate(const EspNowConfig& c) {
    auto nonzero=[](const auto& a) { return std::any_of(a.begin(),a.end(),[](auto b){return b!=0;}); };
    if(!c.channel || c.channel>14 || !c.peerCount || c.peerCount>kPeersMax || !nonzero(c.pmk)) return Status::Invalid;
    for(std::size_t i=0;i<c.peerCount;++i) {
        auto& p=c.peers[i]; if(!p.id || (p.mac[0]&1) || !nonzero(p.mac) || !nonzero(p.lmk)) return Status::Invalid;
        for(std::size_t j=0;j<i;++j) if(c.peers[j].id==p.id || c.peers[j].mac==p.mac) return Status::Invalid;
    }
    return Status::Ok;
}
#ifdef ESP_PLATFORM
EspNowTransport* EspNowTransport::active_=nullptr;
portMUX_TYPE EspNowTransport::lock_=portMUX_INITIALIZER_UNLOCKED;
const EspNowPeer* EspNowTransport::peer(NodeId id) const { for(std::size_t i=0;i<config_.peerCount;++i) if(config_.peers[i].id==id) return &config_.peers[i]; return nullptr; }
void EspNowTransport::received(const esp_now_recv_info_t* info,const std::uint8_t* bytes,int len) {
    if(!info || !bytes || len<=0 || len>int(kFrameMax)) return;
    portENTER_CRITICAL(&lock_);
    auto self=active_;
    if(self && self->rx_) for(std::size_t i=0;i<self->config_.peerCount;++i) {
        auto& p=self->config_.peers[i];
        if(std::memcmp(p.mac.data(),info->src_addr,6)==0 && !(info->des_addr[0]&1)) {
            RxRecord r; r.peer=p.id; r.frame.size=len; std::memcpy(r.frame.bytes.data(),bytes,len);
            if(xQueueSend(self->rx_,&r,0)!=pdTRUE) ++self->counts_.dropped;
            break;
        }
    }
    portEXIT_CRITICAL(&lock_);
}
void EspNowTransport::sent(const std::uint8_t* mac,esp_now_send_status_t status) {
    portENTER_CRITICAL(&lock_);
    auto self=active_;
    if(self && self->outcomes_ && self->inFlight_ && mac) {
        auto p=self->peer(self->current_.peer);
        if(p && std::memcmp(p->mac.data(),mac,6)==0) {
            TxOutcome result{self->current_.peer,self->current_.id,status==ESP_NOW_SEND_SUCCESS};
            if(xQueueSend(self->outcomes_,&result,0)!=pdTRUE) ++self->counts_.dropped;
        }
    }
    portEXIT_CRITICAL(&lock_);
}
Status EspNowTransport::begin() {
    if(running_) return Status::Busy;
    if(validate(config_)!=Status::Ok || config_.peerCount>CONFIG_ESP_WIFI_ESPNOW_MAX_ENCRYPT_NUM) return Status::Invalid;
    portENTER_CRITICAL(&lock_); bool occupied=active_!=nullptr; if(!occupied) active_=this; portEXIT_CRITICAL(&lock_);
    if(occupied) return Status::Busy;
    auto fail=[this]() { shutdown(); return Status::Unavailable; };
    rx_=xQueueCreate(kQueueSize,sizeof(RxRecord)); tx_=xQueueCreate(kQueueSize,sizeof(TxRecord)); outcomes_=xQueueCreate(kQueueSize,sizeof(TxOutcome));
    if(!rx_ || !tx_ || !outcomes_) return fail();
    if(nvs_flash_init()!=ESP_OK) return fail(); // Never erase provisioned storage on an init error.
    if(esp_netif_init()!=ESP_OK) return fail();
    auto e=esp_event_loop_create_default(); if(e!=ESP_OK && e!=ESP_ERR_INVALID_STATE) return fail();
    wifi_init_config_t init=WIFI_INIT_CONFIG_DEFAULT();
    if(esp_wifi_init(&init)!=ESP_OK) return fail();
    wifi_=true;
    if(esp_wifi_set_storage(WIFI_STORAGE_RAM)!=ESP_OK || esp_wifi_set_mode(WIFI_MODE_STA)!=ESP_OK || esp_wifi_start()!=ESP_OK ||
       esp_wifi_set_ps(WIFI_PS_NONE)!=ESP_OK || esp_wifi_set_channel(config_.channel,WIFI_SECOND_CHAN_NONE)!=ESP_OK) return fail();
    if(esp_now_init()!=ESP_OK) return fail();
    now_=true;
    if(esp_now_set_pmk(config_.pmk.data())!=ESP_OK) return fail();
    for(std::size_t i=0;i<config_.peerCount;++i) {
        esp_now_peer_info_t p{}; auto& src=config_.peers[i];
        std::memcpy(p.peer_addr,src.mac.data(),6); std::memcpy(p.lmk,src.lmk.data(),16);
        p.channel=config_.channel; p.ifidx=WIFI_IF_STA; p.encrypt=true;
        if(esp_now_add_peer(&p)!=ESP_OK) return fail();
    }
    if(esp_now_register_recv_cb(received)!=ESP_OK || esp_now_register_send_cb(sent)!=ESP_OK) return fail();
    running_=true; return Status::Ok;
}
bool EspNowTransport::available(NodeId p) const { return running_ && peer(p); }
Status EspNowTransport::submit(const TxRecord& r) {
    if(!running_) return Status::NotConfigured;
    if(!peer(r.peer)) return Status::MissingPeer;
    if(!r.frame.size || r.frame.size>kFrameMax) return Status::Invalid;
    if(r.deadline<=clock_.now()) return Status::Expired;
    return xQueueSend(tx_,&r,0)==pdTRUE?Status::Ok:Status::Full;
}
void EspNowTransport::tick() {
    if(!running_ || inFlight_) return;
    if(xQueueReceive(tx_,&current_,0)!=pdTRUE) return;
    auto p=peer(current_.peer);
    portENTER_CRITICAL(&lock_); inFlight_=true; portEXIT_CRITICAL(&lock_);
    if(current_.deadline<=clock_.now() || esp_now_send(p->mac.data(),current_.frame.bytes.data(),current_.frame.size)!=ESP_OK) {
        TxOutcome r{current_.peer,current_.id,false,false}; xQueueSend(outcomes_,&r,0);
    } else {portENTER_CRITICAL(&lock_);++counts_.submitted;portEXIT_CRITICAL(&lock_);}
}
bool EspNowTransport::pollReceived(RxRecord& r) { return rx_ && xQueueReceive(rx_,&r,0)==pdTRUE; }
bool EspNowTransport::pollOutcome(TxOutcome& r) {
    if(!outcomes_ || xQueueReceive(outcomes_,&r,0)!=pdTRUE) return false;
    portENTER_CRITICAL(&lock_); inFlight_=false; portEXIT_CRITICAL(&lock_); return true;
}
void EspNowTransport::shutdown() {
    portENTER_CRITICAL(&lock_); if(active_==this) active_=nullptr; portEXIT_CRITICAL(&lock_);
    running_=false;
    if(now_) {esp_now_unregister_recv_cb();esp_now_unregister_send_cb();esp_now_deinit();now_=false;}
    if(wifi_) {esp_wifi_stop();esp_wifi_deinit();wifi_=false;}
    if(rx_) {vQueueDelete(rx_);rx_=nullptr;} if(tx_) {vQueueDelete(tx_);tx_=nullptr;} if(outcomes_) {vQueueDelete(outcomes_);outcomes_=nullptr;}
    inFlight_=false;
}
TransportCounters EspNowTransport::counters() const {portENTER_CRITICAL(&lock_);auto c=counts_;portEXIT_CRITICAL(&lock_);return c;}
void EspNowTransport::cancelPeer(NodeId peer){
    if(!tx_)return;
    TxRecord queued;auto n=uxQueueMessagesWaiting(tx_);
    while(n-- && xQueueReceive(tx_,&queued,0)==pdTRUE){if(queued.peer!=peer)xQueueSend(tx_,&queued,0);else {portENTER_CRITICAL(&lock_);++counts_.dropped;portEXIT_CRITICAL(&lock_);}}
    // A frame already submitted to Wi-Fi cannot be recalled. Endpoint policy still rejects it.
}
#else
Status EspNowTransport::begin() { return Status::Unsupported; }
bool EspNowTransport::available(NodeId) const { return false; }
Status EspNowTransport::submit(const TxRecord&) { return Status::Unsupported; }
void EspNowTransport::tick() {}
bool EspNowTransport::pollReceived(RxRecord&) { return false; }
bool EspNowTransport::pollOutcome(TxOutcome&) { return false; }
void EspNowTransport::shutdown() { running_=false; }
TransportCounters EspNowTransport::counters() const {return counts_;}
void EspNowTransport::cancelPeer(NodeId){}
#endif
}
