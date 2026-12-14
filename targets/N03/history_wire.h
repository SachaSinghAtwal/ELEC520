#pragma once

#include "network_record.h"
#include "room_history.h"

inline size_t encodeHistory(const elec520::HistoryRecord& record, uint8_t (&out)[96]) {
    writeBe(out, 4, record.sequence);
    out[4] = static_cast<uint8_t>(record.kind);
    writeBe(out + 5, 4, record.uptimeMs);
    if (record.kind == elec520::HistoryKind::Event) {
        out[9] = record.resource;
        out[10] = record.eventType;
        writeBe(out + 11, 4, static_cast<uint32_t>(record.value));
        return 15;
    }
    out[9] = record.channelCount;
    size_t position = 10;
    for (uint8_t index = 0; index < record.channelCount; ++index) {
        const auto& channel = record.channels[index];
        writeBe(out + position, 8, static_cast<uint64_t>(channel.sum));
        writeBe(out + position + 8, 4, static_cast<uint32_t>(channel.minimum));
        writeBe(out + position + 12, 4, static_cast<uint32_t>(channel.maximum));
        writeBe(out + position + 16, 4, static_cast<uint32_t>(channel.latest));
        out[position + 20] = static_cast<uint8_t>(channel.count);
        out[position + 21] = (record.validMask >> index) & 1;
        position += 22;
    }
    return position;
}
