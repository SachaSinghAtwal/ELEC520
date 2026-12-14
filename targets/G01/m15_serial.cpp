#include "m15_serial.h"

#include <algorithm>

namespace home {

namespace protocol {
void put16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v >> 8);
    p[1] = static_cast<uint8_t>(v);
}

void put32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v >> 24);
    p[1] = static_cast<uint8_t>(v >> 16);
    p[2] = static_cast<uint8_t>(v >> 8);
    p[3] = static_cast<uint8_t>(v);
}

uint16_t get16(const uint8_t* p) {
    return (static_cast<uint16_t>(p[0]) << 8) | p[1];
}

uint32_t get32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           p[3];
}
}  // namespace protocol

namespace serial {
uint32_t crc32c(const uint8_t* p, size_t n) {
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int b = 0; b < 8; ++b) {
            c = (c >> 1) ^ (0x82f63b78u & (0u - (c & 1u)));
        }
    }
    return c ^ 0xffffffffu;
}

Status encode(const Envelope& e, std::array<uint8_t, kEncoded>& out, size_t& n) {
    n = 0;
    if (e.size > kPayload) return Status::Invalid;
    std::array<uint8_t, kDecoded> raw{};
    raw[0] = 1;
    raw[1] = e.type;
    protocol::put16(&raw[2], static_cast<uint16_t>(e.size));
    protocol::put32(&raw[4], e.sequence);
    std::copy_n(e.payload.begin(), e.size, raw.begin() + 8);
    auto len = e.size + 8;
    protocol::put32(&raw[len], crc32c(raw.data(), len));
    len += 4;

    size_t codeIndex = 0;
    n = 1;
    uint8_t code = 1;
    for (size_t i = 0; i < len; ++i) {
        if (raw[i] == 0) {
            out[codeIndex] = code;
            codeIndex = n++;
            code = 1;
        } else {
            out[n++] = raw[i];
            if (++code == 255) {
                out[codeIndex] = code;
                codeIndex = n++;
                code = 1;
            }
        }
    }
    out[codeIndex] = code;
    out[n++] = 0;
    return Status::Ok;
}

void Parser::feed(uint8_t b) {
    if (b) {
        if (discarding_) return;
        if (size_ == buffer_.size()) {
            discarding_ = true;
            size_ = 0;
            ++errors;
        } else {
            buffer_[size_++] = b;
        }
        return;
    }
    if (discarding_) {
        discarding_ = false;
        size_ = 0;
        return;
    }
    if (!size_) return;

    std::array<uint8_t, kDecoded> raw{};
    size_t r = 0;
    size_t i = 0;
    bool valid = true;
    while (i < size_ && valid) {
        const auto code = buffer_[i++];
        if (!code || i + code - 1 > size_) {
            valid = false;
            break;
        }
        for (unsigned j = 1; j < code; ++j) {
            if (r == raw.size()) {
                valid = false;
                break;
            }
            raw[r++] = buffer_[i++];
        }
        if (valid && code != 255 && i < size_) {
            if (r == raw.size()) {
                valid = false;
            } else {
                raw[r++] = 0;
            }
        }
    }
    size_ = 0;
    if (!valid || r < 12 || raw[0] != 1 || protocol::get16(&raw[2]) > kPayload ||
        r != 12u + protocol::get16(&raw[2]) ||
        protocol::get32(&raw[r - 4]) != crc32c(raw.data(), r - 4)) {
        ++errors;
        return;
    }

    Envelope e;
    e.type = raw[1];
    e.sequence = protocol::get32(&raw[4]);
    e.size = r - 12;
    std::copy_n(raw.begin() + 8, e.size, e.payload.begin());
    if (!ready_.push(e)) ++errors;
}
}  // namespace serial

}  // namespace home
