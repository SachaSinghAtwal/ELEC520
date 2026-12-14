// Define how room peers exchange messages and track a live connection. Bench margin note from Sacha.
#pragma once
#include "home/hal.hpp"
#include "home/transport.hpp"
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "esp_now.h"
#endif
namespace home {
struct EspNowPeer { NodeId id=0; std::array<std::uint8_t,6> mac{}; std::array<std::uint8_t,16> lmk{}; };
struct EspNowConfig {
    std::uint8_t channel=0; std::array<std::uint8_t,16> pmk{};
    std::array<EspNowPeer,kPeersMax> peers{}; std::size_t peerCount=0;
};
Status validate(const EspNowConfig&);
class EspNowTransport final : public ITransport {
    EspNowConfig config_; [[maybe_unused]] IClock& clock_; bool running_=false;
    TransportCounters counts_{};
#ifdef ESP_PLATFORM
    QueueHandle_t rx_=nullptr, tx_=nullptr, outcomes_=nullptr;
    TxRecord current_{}; bool inFlight_=false, wifi_=false, now_=false;
    static EspNowTransport* active_;
    static portMUX_TYPE lock_;
    static void received(const esp_now_recv_info_t*,const std::uint8_t*,int);
    static void sent(const std::uint8_t*,esp_now_send_status_t);
    const EspNowPeer* peer(NodeId) const;
#endif
public:
    EspNowTransport(EspNowConfig c,IClock& t):config_(c),clock_(t){}
    ~EspNowTransport() override { shutdown(); }
    Status begin() override;
    bool available(NodeId) const override;
    Status submit(const TxRecord&) override;
    void tick() override;
    bool pollReceived(RxRecord&) override;
    bool pollOutcome(TxOutcome&) override;
    void shutdown() override;
    TransportCounters counters() const override;
    void cancelPeer(NodeId) override;
};
}
