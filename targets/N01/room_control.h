#pragma once

#include <cstdint>

namespace home::room {

struct SensorConfig {
    std::int32_t openCentiC;
    std::int32_t closeCentiC;
    std::uint32_t maxSampleAgeMs;
};

struct OutputConfig {
    std::uint16_t closedDegrees;
    std::uint16_t openDegrees;
    std::uint32_t overrideMs;
};

class State {
public:
    constexpr State(SensorConfig sensor, OutputConfig output)
        : sensor_(sensor), output_(output), degrees_(output.closedDegrees) {}

    constexpr bool configured() const {
        return sensor_.closeCentiC < sensor_.openCentiC &&
               output_.closedDegrees < output_.openDegrees &&
               output_.openDegrees <= 180 &&
               output_.overrideMs > 0;
    }

    void pressLight() {
        setLight(!lightOn_);
    }

    void setLight(bool on) {
        lightOn_ = on;
        ++lightVersion_;
    }

    void pressWindow(std::uint32_t nowMs) {
        targetWindow(degrees_ == output_.closedDegrees ? output_.openDegrees : output_.closedDegrees, nowMs);
    }

    bool targetWindow(std::uint32_t degrees, std::uint32_t nowMs) {
        if (!configured() || degrees < output_.closedDegrees || degrees > output_.openDegrees) return false;
        degrees_ = static_cast<std::uint16_t>(degrees);
        ++windowVersion_;
        manual_ = true;
        manualStartMs_ = nowMs;
        return true;
    }

    void tick(std::uint32_t nowMs) {
        if (manual_ && nowMs - manualStartMs_ >= output_.overrideMs) manual_ = false;
    }

    void observeTemperature(std::int32_t centiC, std::uint32_t ageMs, std::uint32_t nowMs, bool valid) {
        tick(nowMs);
        if (!configured() || !valid || ageMs > sensor_.maxSampleAgeMs || manual_) return;
        if (centiC >= sensor_.openCentiC) setWindow(true);
        if (centiC <= sensor_.closeCentiC) setWindow(false);
    }

    bool lightOn() const { return lightOn_; }
    bool manualWindow() const { return manual_; }
    std::uint16_t commandedDegrees() const {
        return degrees_;
    }
    std::uint32_t lightVersion() const { return lightVersion_; }
    std::uint32_t windowVersion() const { return windowVersion_; }

private:
    void setWindow(bool open) {
        const auto target = open ? output_.openDegrees : output_.closedDegrees;
        if (degrees_ == target) return;
        degrees_ = target;
        ++windowVersion_;
    }

    SensorConfig sensor_;
    OutputConfig output_;
    bool lightOn_ = false;
    std::uint16_t degrees_;
    bool manual_ = false;
    std::uint32_t manualStartMs_ = 0;
    std::uint32_t lightVersion_ = 1;
    std::uint32_t windowVersion_ = 1;
};

}  // namespace home::room
