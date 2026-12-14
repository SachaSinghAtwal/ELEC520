// Keep radio transactions and radio state explicit. Bench margin note from Hayden.
#pragma once
#include "home/lora.hpp"
namespace home {
class Ra02RadioHal;
struct Ra02Pins {
    int sck=-1, miso=-1, mosi=-1, cs=-1, reset=-1;
    int spiHost=2; // physical SPI bus number, not the SDK enum value of SPI2_HOST
    std::uint32_t spiClockHz=2000000;
};
Status validate(const Ra02Pins&);
// SX1278 has no BUSY pin. This adapter polls IRQ registers in the owner task;
// DIO0..DIO5 need not be wired. No SPI or decoding occurs in an ISR.
struct IRa02Radio {
    virtual ~IRa02Radio()=default;
    virtual Status begin(const Ra02Pins&,const LoRaConfig&)=0;
    virtual Status startReceive()=0;
    virtual Status startTransmit(const Frame&)=0;
    virtual Status poll(bool& txDone,bool& rxDone,bool& crcError)=0;
    virtual Status read(Frame&)=0;
    virtual Status standby()=0;
    virtual void shutdown()=0;
};
// Raw point-to-point LoRa has no MAC source address. This is a bounded, untrusted
// routing hint only; Communications ALWAYS authenticates against the chosen peer.
// Member 2 must supply a pure, non-consuming header/session hint parser for multi-peer RX.
struct ILoRaPeerResolver {virtual ~ILoRaPeerResolver()=default; virtual Status resolve(const Frame&,NodeId&)=0;};
struct SinglePeerLoRaResolver final : ILoRaPeerResolver {
    NodeId peer; explicit SinglePeerLoRaResolver(NodeId p):peer(p){}
    Status resolve(const Frame&,NodeId& p) override {p=peer;return peer?Status::Ok:Status::NotConfigured;}
};
struct Ra02Config {
    Ra02Pins pins{}; std::array<NodeId,kPeersMax> peers{};std::size_t peerCount=0;
    Millis txMarginMs=100; // measured host/SPI/poll margin, not application ACK timeout
};
class Ra02Driver final : public ILoRaDriver {
    Ra02Config config_; IClock& clock_; IRa02Radio& radio_; ILoRaPeerResolver& resolver_;
    LoRaConfig modem_{}; bool configured_=false,running_=false,transmitting_=false;
    TxRecord current_{};Millis txLimit_=0;
    Queue<RxRecord> rx_;Queue<TxOutcome> outcomes_;TransportCounters counts_{};
    bool known(NodeId) const;
    void complete(bool);
public:
    Ra02Driver(Ra02Config c,IClock& t,IRa02Radio& r,ILoRaPeerResolver& p):config_(c),clock_(t),radio_(r),resolver_(p){}
    Status configure(const LoRaConfig&) override;
    Status begin() override;
    bool available(NodeId)const override;
    bool canSubmit()const override{return running_ && !transmitting_ && outcomes_.size()<kQueueSize;}
    Status submit(const TxRecord&) override;
    void tick() override;
    bool pollReceived(RxRecord& r)override{return rx_.pop(r);}
    bool pollOutcome(TxOutcome& r)override{return outcomes_.pop(r);}
    void cancelPeer(NodeId) override;
    void shutdown()override;
    TransportCounters counters()const override{return counts_;}
};
// Real RadioLib 7.8.1 / ESP-IDF backend. Host begin returns Unsupported, never mock success.
class RadioLibRa02Radio final : public IRa02Radio {
    struct Impl;Impl* impl_=nullptr;Ra02RadioHal* providedHal_=nullptr;
public:
    RadioLibRa02Radio()=default;
    explicit RadioLibRa02Radio(Ra02RadioHal& hal):providedHal_(&hal){}
    ~RadioLibRa02Radio()override;
    RadioLibRa02Radio(const RadioLibRa02Radio&)=delete;
    RadioLibRa02Radio& operator=(const RadioLibRa02Radio&)=delete;
    Status begin(const Ra02Pins&,const LoRaConfig&)override;
    Status startReceive()override;
    Status startTransmit(const Frame&)override;
    Status poll(bool&,bool&,bool&)override;
    Status read(Frame&)override;
    Status standby()override;
    void shutdown()override;
};
}
