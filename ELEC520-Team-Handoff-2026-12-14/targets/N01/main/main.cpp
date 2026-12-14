// Join the target-specific pieces at the application entry point. Bench margin note from Jamie.
// N01 - ESP32-C6 Super Mini #6 | Core onboarding demonstration.
// Starts fail-closed (pins disabled, peer blocked) until Gatekeeper KeyBank approves JOIN_REQ.
#include "home/airtime_ledger.hpp"
#include "home/commands.hpp"
#include "home/comms_security_adapter.hpp"
#include "home/discovery.hpp"
#include "home/espnow.hpp"
#include "home/journal.hpp"
#include "home/lora.hpp"
#include "home/ra02.hpp"
#include "home/router.hpp"

#ifdef ESP_PLATFORM
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#endif

#include <cstring>

namespace {
#ifdef ESP_PLATFORM
constexpr const char* kTag = "N01";
#endif
constexpr home::m05::DeviceKey8 kN01DeviceKey8 = 0xA6;  // unique 8-bit key for N01

struct N01BoardPolicy {
    bool verified = false;
    bool hardwareEnable = false;
    int statusLedPin = -1;
    int userLedPin = -1;
    int buttonPin = -1;
};

struct N01LocalController final : home::commands::IResourceController {
    home::ResourceId lightRes = home::makeResourceId(home::ids::N01, 1);
    home::BootId bootId = 1;
    home::StateVersion version = 1;
    std::int32_t brightnessBp = 0;
    bool inhibited = true;
    bool localManualLease = false;

    bool readState(home::ResourceId r, home::StateVersion& outVer, std::int32_t& outVal,
                   bool& outInh, bool& outLease) const override {
        if (r != lightRes) return false;
        outVer = version; outVal = brightnessBp; outInh = inhibited; outLease = localManualLease;
        return true;
    }
    home::WireStatus validateCommand(home::ResourceId r, home::Action a, std::int32_t v) const override {
        if (r != lightRes) return home::WireStatus::UNSUPPORTED;
        if (a == home::Action::SET && (v < 0 || v > 10000)) return home::WireStatus::REJECTED_RANGE;
        if (a != home::Action::SET && a != home::Action::STOP) return home::WireStatus::UNSUPPORTED;
        return home::WireStatus::OK;
    }
    void applyAtomic(const home::Command& cmd, const home::AuthContext&, home::MonoMs nowMs,
                     home::CommandResult& out) override {
        out = {cmd.id, cmd.resource, bootId, version, home::WireStatus::INHIBITED, brightnessBp, nowMs};
        if (inhibited || localManualLease) return;
        if (cmd.expectedVersion != version) { out.status = home::WireStatus::REJECTED_STALE; return; }
        brightnessBp = (cmd.action == home::Action::STOP) ? 0 : cmd.value;
        ++version;
        out.stateVersion = version;
        out.status = home::WireStatus::APPLIED;
        out.appliedValue = brightnessBp;
    }
};

struct SystemClock final : home::IClock {
    home::Millis now() const override {
#ifdef ESP_PLATFORM
        return static_cast<home::Millis>(esp_timer_get_time() / 1000ULL);
#else
        return 1000;
#endif
    }
};

struct LogDiagnostics final : home::IDiagnostics {
    void report(const char* msg) override {
#ifdef ESP_PLATFORM
        ESP_LOGI(kTag, "%s", msg ? msg : "(null)");
#else
        (void)msg;
#endif
    }
};

bool boardConfigPermitsHardware(const N01BoardPolicy& b) {
    return b.verified && b.hardwareEnable && b.statusLedPin >= 0 && b.userLedPin >= 0 && b.buttonPin >= 0 &&
           b.statusLedPin != b.userLedPin && b.userLedPin != b.buttonPin && b.statusLedPin != b.buttonPin;
}
}  // namespace

extern "C" void app_main(void) {
#ifdef ESP_PLATFORM
    if (nvs_flash_init() != ESP_OK) {
        ESP_LOGE(kTag, "NVS init failed; halting remote outputs (fail closed)");
        return;
    }
#endif
    static SystemClock sClock;
    static LogDiagnostics sDiag;
    static N01BoardPolicy sBoard{};
    static N01LocalController sCtrl;

#ifdef ESP_PLATFORM
    static home::journal::EspPartitionStorage sStorage("journal");
    if (sStorage.init() != home::Status::Ok) {
        ESP_LOGE(kTag, "Journal partition missing; keeping local safety state");
        return;
    }
#else
    static home::journal::InMemoryFlashStorage sStorage(36);
#endif
    static home::journal::JournalService sJournal;
    home::journal::JournalConfig jCfg{};
    jCfg.localNode = home::ids::N01;
    if (sJournal.begin(jCfg, sStorage) != home::Status::Ok) {
        sCtrl.inhibited = true;
        return;
    }
    sCtrl.bootId = sJournal.activeBoot();
    sCtrl.inhibited = !boardConfigPermitsHardware(sBoard);

#ifdef ESP_PLATFORM
    static home::MbedTlsCrypto sCrypto;
#else
    static home::BcryptCrypto sCrypto;
#endif
    static home::m05::KeyStore sKeyStore{};
    sKeyStore.local = home::ids::N01;
    sKeyStore.boot = sCtrl.bootId;
    sKeyStore.localKey = kN01DeviceKey8;
#ifdef ESP_PLATFORM
    if (esp_read_mac(sKeyStore.localMac.data(), ESP_MAC_WIFI_STA) != ESP_OK) return;
#else
    sKeyStore.localMac = {0x02, 0x00, 0x00, 0x00, 0x00, 0x06};
#endif
    // Peer starts unverified (blocked) until Gatekeeper KeyBank approves JOIN_REQ.
    sKeyStore.peers[0] = {home::ids::A01, kN01DeviceKey8, {}, false};
    sKeyStore.peerCount = 1;

    static home::m05::SecuritySessionManager sSessionMgr;
    const bool securityReady = (sSessionMgr.begin(sKeyStore) == home::Status::Ok);
    static home::m05::M05SecureChannel sChan(sSessionMgr);
    static home::m05::M05AdmissionPolicy sAdmission(sSessionMgr);
    static home::m05::M05SecurityControlPlane sControlPlane(sSessionMgr, sClock, home::ids::A01);

    static home::commands::M05Authoriser sAuthz(sSessionMgr);
    static home::commands::CommandService sCmdSvc;
    (void)sCmdSvc.begin({home::ids::N01, sCtrl.bootId, 60000, 10000, 600000}, sCtrl, sAuthz, sCrypto);

    static home::discovery::DiscoveryService sDisc;
    if (sDisc.begin({home::ids::N01, 5000, 30000}, sCrypto) == home::Status::Ok) {
        using namespace home::discovery;
        static ParsedDescriptor sDesc{};
        sDesc.nodeId = home::ids::N01; sDesc.bootId = sCtrl.bootId; sDesc.descriptorRevision = 1;
        std::strcpy(sDesc.firmwareVersion.data(), "n01-v1.0-dev");
        std::strcpy(sDesc.configHash.data(), "UNPROVISIONED_CFG");
        std::strcpy(sDesc.roomId.data(), "unassigned");
        std::strcpy(sDesc.label.data(), "N01 Onboarding Demo");
        auto addR = [&](std::uint16_t loc, ResourceKindId k, const char* kn, const char* lbl,
                        const char* unit, std::int32_t sc, std::int32_t mx, AccessMode acc, std::uint16_t act) {
            auto& r = sDesc.resources[sDesc.resourceCount++];
            r.resourceId = home::makeResourceId(home::ids::N01, loc); std::strcpy(r.providerId.data(), "N01");
            r.kind = k; std::strcpy(r.kindName.data(), kn); std::strcpy(r.label.data(), lbl);
            std::strcpy(r.description.data(), lbl); std::strcpy(r.unit.data(), unit);
            r.scale = sc; r.maxValue = mx; r.access = acc; r.actionsMask = act; r.quality = home::Quality::INVALID;
        };
        addR(1, ResourceKindId::Light, "light", "Demo Light", "basis_points", 100, 10000, AccessMode::ReadWrite, 3);
        addR(2, ResourceKindId::Input, "input", "Demo Button", "bool", 1, 1, AccessMode::ReadOnly, 0);
        addR(3, ResourceKindId::NodeHealth, "node_health", "Node Health", "state", 1, 3, AccessMode::ReadOnly, 0);
        (void)sDisc.setLocalDescriptor(sDesc);
    }

    static home::EspNowConfig sEspCfg{};
    static home::EspNowTransport sEspNow(sEspCfg, sClock);
    static home::RadioLibRa02Radio sLoraRadio;
    static home::m05::M05LoRaPeerResolver sLoraResolver(sSessionMgr);
    static home::Ra02Config sLoraDrvCfg{{}, {home::ids::A01}, 1, 100};  // pins stay -1 until verified
    static home::Ra02Driver sLoraDriver(sLoraDrvCfg, sClock, sLoraRadio, sLoraResolver);
    static home::NvsReservationStore sLoraLedgerStore("n01_lora", "hold_ms");
    static home::ConservativeAirtimeLedger sLoraLedger(sClock, sLoraLedgerStore);
    static home::LoRaConfig sLoraCfg{false, 433500000, 433050000, 434790000, 125000, 7, 1, 8, true, true, false, 10, 10, 10000, 3000};
    static home::LoRaTransport sLora(sLoraCfg, sClock, &sLoraDriver, &sLoraLedger);
    static home::Communications sComms;
    static home::Dependencies sDeps{sClock, sEspNow, sLora, sChan, sDiag, &sAdmission};
    if (securityReady && sComms.begin({home::ids::N01, {home::ids::A01}, 1, home::Profile::Integrated, 500, 3000, 5000, false, true}, sDeps) == home::Status::Ok) {
        (void)sControlPlane.requestJoin(sComms, sClock.now() + 5000);
    }

    for (;;) {
        const home::MonoMs now = sClock.now();
        sComms.tick();
        sControlPlane.tick(sComms);
        for (home::DeliveryResult dr{}; sComms.pollDeliveryResult(dr);) {}
        sCmdSvc.executePending(now);
        sDisc.tick(now);
        (void)sJournal.service(now);
#ifdef ESP_PLATFORM
        vTaskDelay(pdMS_TO_TICKS(20));
#else
        break;
#endif
    }
}
