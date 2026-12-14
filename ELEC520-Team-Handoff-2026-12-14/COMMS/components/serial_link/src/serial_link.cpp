// Keep the wire format shared by both ends of the link. Bench margin note from Liam.
#include "home/serial_link.hpp"
#include "home/protocol.hpp"
#include <algorithm>
namespace home::serial {
std::uint32_t crc32c(const std::uint8_t* p,std::size_t n) {
    std::uint32_t c=0xffffffffu; for(std::size_t i=0;i<n;++i) { c^=p[i]; for(int b=0;b<8;++b) c=(c>>1)^(0x82f63b78u & (0u-(c&1u))); } return c^0xffffffffu;
}
Status encode(const Envelope& e,std::array<std::uint8_t,kEncoded>& out,std::size_t& n) {
    n=0; if(e.size>kPayload) return Status::Invalid;
    std::array<std::uint8_t,kDecoded> raw{}; raw[0]=1; raw[1]=e.type; protocol::put16(&raw[2],e.size); protocol::put32(&raw[4],e.sequence);
    std::copy_n(e.payload.begin(),e.size,raw.begin()+8); auto len=e.size+8; protocol::put32(&raw[len],crc32c(raw.data(),len)); len+=4;
    std::size_t codeIndex=0; n=1; std::uint8_t code=1;
    for(std::size_t i=0;i<len;++i) {
        if(raw[i]==0) { out[codeIndex]=code; codeIndex=n++; code=1; }
        else { out[n++]=raw[i]; if(++code==255) { out[codeIndex]=code; codeIndex=n++; code=1; } }
    }
    out[codeIndex]=code; out[n++]=0; return Status::Ok;
}
void Parser::feed(std::uint8_t b) {
    if(b) { if(discarding_) return; if(size_==buffer_.size()) { discarding_=true; size_=0; ++errors; } else buffer_[size_++]=b; return; }
    if(discarding_) { discarding_=false; size_=0; return; }
    if(!size_) return;
    std::array<std::uint8_t,kDecoded> raw{}; std::size_t r=0,i=0; bool valid=true;
    while(i<size_ && valid) {
        auto code=buffer_[i++]; if(!code || i+code-1>size_) { valid=false; break; }
        for(unsigned j=1;j<code;++j) { if(r==raw.size()) {valid=false;break;} raw[r++]=buffer_[i++]; }
        if(valid && code!=255 && i<size_) { if(r==raw.size()) valid=false; else raw[r++]=0; }
    }
    size_=0;
    if(!valid || r<12 || raw[0]!=1 || protocol::get16(&raw[2])>kPayload || r!=12u+protocol::get16(&raw[2]) || protocol::get32(&raw[r-4])!=crc32c(raw.data(),r-4)) { ++errors; return; }
    Envelope e; e.type=raw[1]; e.sequence=protocol::get32(&raw[4]); e.size=r-12; std::copy_n(raw.begin()+8,e.size,e.payload.begin()); if(!ready_.push(e)) ++errors;
}
Status forwardSealed(const Envelope& e,NodeId peer,MessageId id,Millis deadline,ITransport& t) {
    if(e.type!=1 || !e.size || e.size>kFrameMax || !peer || !id) return Status::Invalid;
    TxRecord tx; tx.peer=peer; tx.id=id; tx.deadline=deadline; tx.frame.size=e.size; std::copy_n(e.payload.begin(),e.size,tx.frame.bytes.begin()); return t.submit(tx);
}
Status wrapSealed(const Frame& f,std::uint32_t seq,Envelope& e) {
    if(!f.size || f.size>kFrameMax) return Status::Invalid;
    e={}; e.type=1; e.sequence=seq; e.size=f.size; std::copy_n(f.bytes.begin(),f.size,e.payload.begin()); return Status::Ok;
}
}
