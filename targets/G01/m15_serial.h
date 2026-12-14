#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace home {

enum class Status : uint8_t { Ok = 0, Invalid = 1 };

template <typename T, size_t Capacity>
class Queue {
public:
    bool push(const T& item) {
        if (count_ >= Capacity) return false;
        items_[(head_ + count_) % Capacity] = item;
        ++count_;
        return true;
    }

    bool pop(T& out) {
        if (count_ == 0) return false;
        out = items_[head_];
        head_ = (head_ + 1) % Capacity;
        --count_;
        return true;
    }

private:
    std::array<T, Capacity> items_{};
    size_t head_ = 0;
    size_t count_ = 0;
};

namespace protocol {
void put16(uint8_t* p, uint16_t v);
void put32(uint8_t* p, uint32_t v);
uint16_t get16(const uint8_t* p);
uint32_t get32(const uint8_t* p);
}  // namespace protocol

namespace serial {
constexpr size_t kPayload = 256;
constexpr size_t kDecoded = 268;
constexpr size_t kEncoded = 271;

struct Envelope {
    uint8_t type = 0;
    uint32_t sequence = 0;
    std::array<uint8_t, kPayload> payload{};
    size_t size = 0;
};

uint32_t crc32c(const uint8_t* p, size_t n);
Status encode(const Envelope& e, std::array<uint8_t, kEncoded>& out, size_t& n);

class Parser {
public:
    uint64_t errors = 0;
    void feed(uint8_t b);
    bool poll(Envelope& e) { return ready_.pop(e); }

private:
    std::array<uint8_t, kEncoded> buffer_{};
    size_t size_ = 0;
    bool discarding_ = false;
    Queue<Envelope, 8> ready_;
};
}  // namespace serial

}  // namespace home
