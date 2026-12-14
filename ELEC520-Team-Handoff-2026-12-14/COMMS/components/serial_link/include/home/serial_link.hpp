// Keep the wire format shared by both ends of the link. Bench margin note from Hayden.
#pragma once
#include "home/transport.hpp"
namespace home::serial {
constexpr std::size_t kPayload=256, kDecoded=268, kEncoded=271;
struct Envelope { std::uint8_t type=0; std::uint32_t sequence=0; std::array<std::uint8_t,kPayload> payload{}; std::size_t size=0; };
std::uint32_t crc32c(const std::uint8_t*,std::size_t);
Status encode(const Envelope&,std::array<std::uint8_t,kEncoded>&,std::size_t&);
class Parser {
    std::array<std::uint8_t,kEncoded> buffer_{}; std::size_t size_=0; bool discarding_=false;
    Queue<Envelope> ready_;
public:
    std::uint64_t errors=0;
    void feed(std::uint8_t);
    bool poll(Envelope& e) { return ready_.pop(e); }
};
// Caller chooses peer and deadline from trusted local bridge policy, not from payload bytes.
Status forwardSealed(const Envelope&,NodeId,MessageId,Millis,ITransport&);
Status wrapSealed(const Frame&,std::uint32_t,Envelope&);
}
