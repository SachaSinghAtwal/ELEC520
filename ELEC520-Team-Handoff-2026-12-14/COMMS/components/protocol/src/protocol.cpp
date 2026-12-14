// Keep the wire format shared by both ends of the link. Bench margin note from Jamie.
#include "home/protocol.hpp"
#include <algorithm>
namespace home::protocol {
void put16(std::uint8_t* p,std::uint16_t v) { p[0]=v>>8; p[1]=v; }
void put32(std::uint8_t* p,std::uint32_t v) { p[0]=v>>24; p[1]=v>>16; p[2]=v>>8; p[3]=v; }
std::uint16_t get16(const std::uint8_t* p) { return (std::uint16_t(p[0])<<8)|p[1]; }
std::uint32_t get32(const std::uint8_t* p) { return (std::uint32_t(p[0])<<24)|(std::uint32_t(p[1])<<16)|(std::uint32_t(p[2])<<8)|p[3]; }
Status encodeDiagnostic(const Message& m,Frame& f) {
    f.size=0;
    if(m.size>kPayloadMax || !m.source || !m.destination || !m.id || unsigned(m.kind)<1 || unsigned(m.kind)>3) return Status::Invalid;
    f.bytes[0]=1; f.bytes[1]=std::uint8_t(m.kind); put16(&f.bytes[2],m.source);
    put16(&f.bytes[4],m.destination); put32(&f.bytes[6],m.id); put16(&f.bytes[10],m.size);
    std::copy_n(m.payload.begin(),m.size,f.bytes.begin()+12); f.size=12+m.size; return Status::Ok;
}
Status decodeDiagnostic(const Frame& f,Message& m) {
    if(f.size<12 || f.size>kFrameMax || f.bytes[0]!=1 || f.bytes[1]<1 || f.bytes[1]>3) return Status::Invalid;
    auto n=get16(&f.bytes[10]); if(n>kPayloadMax || f.size!=12u+n) return Status::Invalid;
    Message out; out.kind=Kind(f.bytes[1]); out.source=get16(&f.bytes[2]); out.destination=get16(&f.bytes[4]); out.id=get32(&f.bytes[6]); out.size=n;
    if(!out.source || !out.destination || !out.id) return Status::Invalid;
    std::copy_n(f.bytes.begin()+12,n,out.payload.begin()); m=out; return Status::Ok;
}
}
