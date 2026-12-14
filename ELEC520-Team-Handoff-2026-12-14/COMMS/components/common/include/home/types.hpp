// Keep board settings and shared definitions close to their callers. Bench margin note from Hayden.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace home {
using NodeId = std::uint16_t;
using MessageId = std::uint32_t;
using Millis = std::uint64_t;
constexpr std::size_t kFrameMax=200, kPayloadMax=148, kQueueSize=8, kPeersMax=6;
enum class Status { Ok, Empty, Invalid, Full, NotConfigured, Unsupported, SecurityUnavailable,
                    MissingPeer, Unavailable, Busy, Expired, OutcomeUnknown, Stopped, Revoked };
enum class Route { Primary, Fallback };
enum class Priority : std::uint8_t { History, Event, Control };
enum class Profile { HostMock, LinkBench, Integrated };
enum class Kind : std::uint8_t { Ping=1, Echo=2, Ack=3 };
struct Frame { std::array<std::uint8_t,kFrameMax> bytes{}; std::size_t size=0; };
// Metadata is supplied/validated by Member 2, never parsed by a radio driver.
struct SecureMetadata { MessageId id=0, acknowledgementFor=0; bool expectsAcknowledgement=false, recoveryProbe=false, securityControl=false; };
struct SealedMessage { MessageId id=0; Frame frame{}; };
struct Message {
    Kind kind=Kind::Ping; NodeId source=0, destination=0; MessageId id=0;
    std::array<std::uint8_t,kPayloadMax> payload{}; std::size_t size=0;
};
template<class T, std::size_t N=kQueueSize> class Queue {
    std::array<T,N> data_{}; std::size_t head_=0, size_=0;
public:
    bool push(const T& v) { if(size_==N) return false; data_[(head_+size_)%N]=v; ++size_; return true; }
    bool pop(T& v) { if(!size_) return false; v=data_[head_]; head_=(head_+1)%N; --size_; return true; }
    void clear() { head_=size_=0; }
    std::size_t size() const { return size_; }
};
struct Statistics {
    std::uint64_t enqueued=0, transportAccepted=0, submitted=0, macSuccess=0, macFailure=0, received=0,
        acknowledged=0, retried=0, duplicate=0, dropped=0, ticks=0, radioTransmitted=0, securityRejected=0;
};
}
