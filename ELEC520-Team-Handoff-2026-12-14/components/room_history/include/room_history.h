// Preserve time-series records across retries and storage handoffs. Bench margin note from dillen.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace elec520 {

enum class HistoryKind : std::uint8_t { Window = 1, Event = 2 };

struct HistoryChannel {
    std::int64_t sum = 0;
    std::int32_t minimum = 0;
    std::int32_t maximum = 0;
    std::int32_t latest = 0;
    std::uint16_t count = 0;
};

struct HistoryRecord {
    std::uint64_t boot = 0;
    std::uint64_t uptimeMs = 0;
    std::array<HistoryChannel, 3> channels{};
    std::uint32_t sequence = 0;
    std::int32_t value = 0;
    std::uint16_t node = 0;
    std::uint16_t latestOffsetMs = 0;
    HistoryKind kind = HistoryKind::Window;
    std::uint8_t channelCount = 0;
    std::uint8_t validMask = 0;
    std::uint8_t resource = 0;
    std::uint8_t eventType = 0;
};

struct HistoryLoss {
    std::uint64_t count = 0;
    std::uint64_t firstUptimeMs = 0;
    std::uint64_t lastUptimeMs = 0;
    std::uint32_t lastSequence = 0;
};

struct HistoryDrops {
    HistoryLoss windows;
    HistoryLoss events;
};

class RoomHistory {
public:
    static constexpr std::uint32_t kWindowMs = 10000;
    static constexpr std::size_t kWindowCapacity = 180;
    static constexpr std::size_t kEventCapacity = 64;

    bool begin(std::uint16_t node, std::uint64_t boot, std::uint32_t nowMs,
               std::uint8_t channelCount) {
        if (node == 0 || boot == 0 || channelCount == 0 || channelCount > 3) return false;
        node_ = node;
        boot_ = boot;
        channelCount_ = channelCount;
        uptimeMs_ = nowMs;
        lastTickMs_ = nowMs;
        active_ = {};
        active_.uptimeMs = uptimeMs_ - uptimeMs_ % kWindowMs;
        nextSequence_ = 0;
        windowHead_ = windowCount_ = eventHead_ = eventCount_ = 0;
        drops_ = {};
        sampled_ = false;
        return true;
    }

    void tick(std::uint32_t nowMs) {
        if (node_ == 0) return;
        uptimeMs_ += std::uint32_t(nowMs - lastTickMs_);
        lastTickMs_ = nowMs;
        const std::uint64_t completed = (uptimeMs_ - active_.uptimeMs) / kWindowMs;
        if (completed == 0) return;
        const std::uint64_t newWindowMs = active_.uptimeMs + completed * kWindowMs;
        const std::uint64_t available = kSequenceLimit - nextSequence_;
        std::uint64_t toRetain = completed < available ? completed : available;

        // A long scheduler gap can close far more windows than the ring can hold.
        if (toRetain > kWindowCapacity) {
            while (windowCount_ != 0) dropWindow();
            const std::uint64_t skipped = toRetain - kWindowCapacity;
            noteDrop(drops_.windows, skipped, active_.uptimeMs,
                     active_.uptimeMs + (skipped - 1) * kWindowMs,
                     std::uint32_t(nextSequence_ + skipped - 1));
            nextSequence_ += skipped;
            const std::uint64_t nextWindowMs = active_.uptimeMs + skipped * kWindowMs;
            active_ = {};
            active_.uptimeMs = nextWindowMs;
            toRetain = kWindowCapacity;
        }
        for (std::uint64_t i = 0; i < toRetain; ++i) {
            pushWindow();
            const std::uint64_t nextWindowMs = active_.uptimeMs + kWindowMs;
            active_ = {};
            active_.uptimeMs = nextWindowMs;
        }
        active_.uptimeMs = newWindowMs;
        sampled_ = false;
    }

    bool sample(std::uint32_t nowMs, const std::int32_t values[3], std::uint8_t validMask) {
        if (node_ == 0 || (validMask >> channelCount_) != 0 || (validMask != 0 && values == nullptr)) {
            return false;
        }
        tick(nowMs);
        const auto offsetMs = std::uint16_t(uptimeMs_ - active_.uptimeMs);
        if (sampled_ && offsetMs == active_.latestOffsetMs) return false;
        sampled_ = true;
        active_.latestOffsetMs = offsetMs;
        active_.validMask = validMask;
        for (std::size_t channel = 0; channel < channelCount_; ++channel) {
            if ((validMask & (1u << channel)) == 0) continue;
            HistoryChannel& stats = active_.channels[channel];
            const auto value = values[channel];
            if (stats.count == 0 || value < stats.minimum) stats.minimum = value;
            if (stats.count == 0 || value > stats.maximum) stats.maximum = value;
            stats.latest = value;
            stats.sum += value;
            ++stats.count;
        }
        return true;
    }

    bool event(std::uint32_t nowMs, std::uint8_t resource, std::uint8_t eventType, std::int32_t value) {
        if (node_ == 0 || resource == 0 || eventType == 0) return false;
        tick(nowMs);
        if (nextSequence_ == kSequenceLimit) return false;
        if (eventCount_ == kEventCapacity) {
            const Event& dropped = events_[eventHead_];
            noteDrop(drops_.events, 1, dropped.uptimeMs, dropped.uptimeMs, dropped.sequence);
            eventHead_ = (eventHead_ + 1) % kEventCapacity;
            --eventCount_;
        }
        events_[(eventHead_ + eventCount_) % kEventCapacity] = {
            uptimeMs_, std::uint32_t(nextSequence_++), value, resource, eventType
        };
        ++eventCount_;
        return true;
    }

    bool oldest(HistoryRecord& out) const {
        if (windowCount_ == 0 && eventCount_ == 0) return false;
        out = {};
        out.node = node_;
        out.boot = boot_;
        if (oldestIsWindow()) {
            const Window& window = windows_[windowHead_];
            out.kind = HistoryKind::Window;
            out.uptimeMs = window.uptimeMs;
            out.sequence = window.sequence;
            out.channels = window.channels;
            out.channelCount = channelCount_;
            out.latestOffsetMs = window.latestOffsetMs;
            out.validMask = window.validMask;
        } else {
            const Event& event = events_[eventHead_];
            out.kind = HistoryKind::Event;
            out.uptimeMs = event.uptimeMs;
            out.sequence = event.sequence;
            out.resource = event.resource;
            out.eventType = event.eventType;
            out.value = event.value;
        }
        return true;
    }

    // The caller supplies only an authenticated H01 durable-storage acknowledgement.
    bool acknowledge(std::uint16_t node, std::uint64_t boot, std::uint32_t sequence) {
        if (node != node_ || boot != boot_ || (windowCount_ == 0 && eventCount_ == 0)) return false;
        if (oldestIsWindow()) {
            if (windows_[windowHead_].sequence != sequence) return false;
            removeWindow();
        } else {
            if (events_[eventHead_].sequence != sequence) return false;
            eventHead_ = (eventHead_ + 1) % kEventCapacity;
            --eventCount_;
        }
        return true;
    }

    const HistoryDrops& drops() const { return drops_; }

private:
    static constexpr std::uint64_t kSequenceLimit = std::uint64_t{1} << 32;

    struct Window {
        std::uint64_t uptimeMs = 0;
        std::array<HistoryChannel, 3> channels{};
        std::uint32_t sequence = 0;
        std::uint16_t latestOffsetMs = 0;
        std::uint8_t validMask = 0;
    };

    struct Event {
        std::uint64_t uptimeMs = 0;
        std::uint32_t sequence = 0;
        std::int32_t value = 0;
        std::uint8_t resource = 0;
        std::uint8_t eventType = 0;
    };

    static void noteDrop(HistoryLoss& loss, std::uint64_t count, std::uint64_t first,
                         std::uint64_t last, std::uint32_t lastSequence) {
        if (loss.count == 0) loss.firstUptimeMs = first;
        loss.count += count;
        loss.lastUptimeMs = last;
        loss.lastSequence = lastSequence;
    }

    bool oldestIsWindow() const {
        return windowCount_ != 0 && (eventCount_ == 0 ||
            windows_[windowHead_].sequence < events_[eventHead_].sequence);
    }

    void removeWindow() {
        windowHead_ = (windowHead_ + 1) % kWindowCapacity;
        --windowCount_;
    }

    void dropWindow() {
        const Window& dropped = windows_[windowHead_];
        noteDrop(drops_.windows, 1, dropped.uptimeMs, dropped.uptimeMs, dropped.sequence);
        removeWindow();
    }

    void pushWindow() {
        if (windowCount_ == kWindowCapacity) dropWindow();
        active_.sequence = std::uint32_t(nextSequence_++);
        windows_[(windowHead_ + windowCount_) % kWindowCapacity] = active_;
        ++windowCount_;
    }

    std::array<Window, kWindowCapacity> windows_{};
    std::array<Event, kEventCapacity> events_{};
    Window active_{};
    HistoryDrops drops_{};
    std::uint64_t uptimeMs_ = 0;
    std::uint64_t boot_ = 0;
    std::uint64_t nextSequence_ = 0;
    std::size_t windowHead_ = 0;
    std::size_t windowCount_ = 0;
    std::size_t eventHead_ = 0;
    std::size_t eventCount_ = 0;
    std::uint32_t lastTickMs_ = 0;
    std::uint16_t node_ = 0;
    std::uint8_t channelCount_ = 0;
    bool sampled_ = false;
};

}  // namespace elec520
