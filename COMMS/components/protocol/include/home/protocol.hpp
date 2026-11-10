#pragma once
#include "home/types.hpp"
namespace home::protocol {
// Proposed diagnostic-only codec. NOT the absent production wire contract.
Status encodeDiagnostic(const Message&, Frame&);
Status decodeDiagnostic(const Frame&, Message&);
void put16(std::uint8_t*,std::uint16_t);
void put32(std::uint8_t*,std::uint32_t);
std::uint16_t get16(const std::uint8_t*);
std::uint32_t get32(const std::uint8_t*);
}
