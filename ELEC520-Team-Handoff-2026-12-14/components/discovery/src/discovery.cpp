// Track which devices can join and how their identities are recognised. Bench margin note from dillen.
#include "home/discovery.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace home::discovery {
namespace {

bool copySafeCStr(char* dst, std::size_t cap, const char* src, std::size_t len) {
    if (len >= cap) return false;
    if (len) std::memcpy(dst, src, len);
    dst[len] = '\0';
    return true;
}

bool safeTextChars(const std::uint8_t* p, std::size_t len, bool allowSpaces) {
    // Reject ASCII controls (0x00..0x1F, 0x7F), C1 controls (U+0080..U+009F -> UTF-8 C2 80..9F),
    // invalid UTF-8 (overlongs, surrogates, > U+10FFFF), and hostile markup/quote/shell chars.
    std::size_t i = 0;
    while (i < len) {
        const std::uint8_t b = p[i];
        if (b < 0x80u) {
            if (b < 0x20u || b == 0x7Fu) return false;
            if (!allowSpaces && b == ' ') return false;
            if (b == '<' || b == '>' || b == '&' || b == '`' || b == '\'' || b == '\\' || b == '"') {
                return false;
            }
            ++i;
            continue;
        }
        std::uint32_t cp = 0;
        std::size_t need = 0;
        if ((b & 0xE0u) == 0xC0u) { cp = b & 0x1Fu; need = 2; }
        else if ((b & 0xF0u) == 0xE0u) { cp = b & 0x0Fu; need = 3; }
        else if ((b & 0xF8u) == 0xF0u) { cp = b & 0x07u; need = 4; }
        else return false;
        if (i + need > len) return false;
        for (std::size_t k = 1; k < need; ++k) {
            if ((p[i + k] & 0xC0u) != 0x80u) return false;
            cp = (cp << 6) | (p[i + k] & 0x3Fu);
        }
        // Overlong / surrogate / out-of-range checks
        if ((need == 2 && cp < 0x80u) || (need == 3 && cp < 0x800u) || (need == 4 && cp < 0x10000u) ||
            cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu) || (cp >= 0x80u && cp <= 0x9Fu)) {
            return false;
        }
        i += need;
    }
    return true;
}

bool isForbiddenPermissionKey(const char* key, std::size_t len) {
    static constexpr const char* kForbidden[] = {
        "acl", "acls", "role", "roles", "permission", "permissions", "key", "keys", "psk",
        "secret", "secrets", "grant", "grants", "admin", "password", "token", "lmk", "pmk"
    };
    for (const char* fk : kForbidden) {
        if (std::strlen(fk) == len && std::memcmp(key, fk, len) == 0) return true;
    }
    return false;
}

ResourceKindId parseKind(const char* s, std::size_t len) {
    auto eq = [&](const char* k) { return std::strlen(k) == len && std::memcmp(s, k, len) == 0; };
    if (eq("temperature")) return ResourceKindId::Temperature;
    if (eq("humidity")) return ResourceKindId::Humidity;
    if (eq("light")) return ResourceKindId::Light;
    if (eq("cover")) return ResourceKindId::Cover;
    if (eq("presence")) return ResourceKindId::Presence;
    if (eq("alarm")) return ResourceKindId::Alarm;
    if (eq("setpoint")) return ResourceKindId::Setpoint;
    if (eq("tilt")) return ResourceKindId::Tilt;
    if (eq("input")) return ResourceKindId::Input;
    if (eq("node_health")) return ResourceKindId::NodeHealth;
    return ResourceKindId::Unknown;
}

bool parseActionName(const char* s, std::size_t len, Action& out) {
    auto eq = [&](const char* k) { return std::strlen(k) == len && std::memcmp(s, k, len) == 0; };
    if (eq("SET")) { out = Action::SET; return true; }
    if (eq("STOP")) { out = Action::STOP; return true; }
    if (eq("ARM")) { out = Action::ARM; return true; }
    if (eq("DISARM")) { out = Action::DISARM; return true; }
    if (eq("SET_THRESHOLD")) { out = Action::SET_THRESHOLD; return true; }
    return false;
}

bool parseQualityName(const char* s, std::size_t len, Quality& out) {
    auto eq = [&](const char* k) { return std::strlen(k) == len && std::memcmp(s, k, len) == 0; };
    if (eq("VALID")) { out = Quality::VALID; return true; }
    if (eq("STALE")) { out = Quality::STALE; return true; }
    if (eq("INVALID")) { out = Quality::INVALID; return true; }
    if (eq("UNSYNCED")) { out = Quality::UNSYNCED; return true; }
    return false;
}

std::uint16_t allowedActionsForKind(ResourceKindId k) {
    switch (k) {
    case ResourceKindId::Light:
    case ResourceKindId::Cover: return kActionMask(Action::SET) | kActionMask(Action::STOP);
    case ResourceKindId::Presence: return kActionMask(Action::ARM) | kActionMask(Action::DISARM);
    case ResourceKindId::Alarm:
        return kActionMask(Action::ARM) | kActionMask(Action::DISARM) | kActionMask(Action::STOP);
    case ResourceKindId::Setpoint:
        return kActionMask(Action::SET) | kActionMask(Action::SET_THRESHOLD);
    case ResourceKindId::Temperature:
    case ResourceKindId::Humidity:
    case ResourceKindId::Tilt:
    case ResourceKindId::Input:
    case ResourceKindId::NodeHealth:
    case ResourceKindId::Unknown:
    default: return 0;
    }
}

bool kindRangeValid(ResourceKindId k, std::int32_t minV, std::int32_t maxV) {
    if (minV > maxV) return false;
    switch (k) {
    case ResourceKindId::Temperature:
    case ResourceKindId::Setpoint: return minV >= -10000 && maxV <= 20000;
    case ResourceKindId::Humidity: return minV >= 0 && maxV <= 10000;
    case ResourceKindId::Light: return minV >= 0 && maxV <= 10000;
    case ResourceKindId::Cover: return minV >= -180 && maxV <= 360;
    default: return true;
    }
}

bool parseU64Decimal(const char* s, std::size_t len, std::uint64_t& out) {
    if (len == 0 || len > 20) return false;
    if (len > 1 && s[0] == '0') return false;
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < len; ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        const std::uint64_t d = std::uint64_t(s[i] - '0');
        if (v > (0xffffffffffffffffull - d) / 10ull) return false;
        v = v * 10ull + d;
    }
    out = v;
    return true;
}

// Strict bounded JSON cursor (no heap, no recursion beyond fixed structural helpers).
struct JsonCursor {
    const std::uint8_t* p = nullptr;
    std::size_t len = 0;
    std::size_t pos = 0;

    void skipWs() {
        while (pos < len && (p[pos] == ' ' || p[pos] == '\t' || p[pos] == '\r' || p[pos] == '\n')) ++pos;
    }
    bool consume(char ch) {
        skipWs();
        if (pos < len && p[pos] == std::uint8_t(ch)) { ++pos; return true; }
        return false;
    }
    // Reads a plain JSON string token without allowing escaped control/quote characters so no hidden
    // injection sequences can hide behind \u003c or similar escapes.
    bool readPlainString(const char*& outPtr, std::size_t& outLen) {
        skipWs();
        if (pos >= len || p[pos] != '"') return false;
        ++pos;
        const std::size_t start = pos;
        while (pos < len && p[pos] != '"') {
            if (p[pos] == '\\' || p[pos] < 0x20u) return false;
            ++pos;
        }
        if (pos >= len || p[pos] != '"') return false;
        outPtr = reinterpret_cast<const char*>(p + start);
        outLen = pos - start;
        ++pos;
        return safeTextChars(p + start, outLen, true);
    }
    bool readInt64(std::int64_t& out) {
        skipWs();
        if (pos >= len) return false;
        bool neg = false;
        if (p[pos] == '-') { neg = true; ++pos; }
        if (pos >= len || p[pos] < '0' || p[pos] > '9') return false;
        if (p[pos] == '0' && pos + 1 < len && p[pos + 1] >= '0' && p[pos + 1] <= '9') return false;
        std::uint64_t mag = 0;
        while (pos < len && p[pos] >= '0' && p[pos] <= '9') {
            const std::uint64_t d = std::uint64_t(p[pos] - '0');
            if (mag > (0x7fffffffffffffffull - d) / 10ull) return false;
            mag = mag * 10ull + d;
            ++pos;
        }
        if (pos < len && (p[pos] == '.' || p[pos] == 'e' || p[pos] == 'E')) return false;  // integers only
        out = neg ? -std::int64_t(mag) : std::int64_t(mag);
        return true;
    }
    bool skipValue(int depth = 0) {
        if (depth > 4) return false;
        skipWs();
        if (pos >= len) return false;
        if (p[pos] == '"') {
            const char* s = nullptr; std::size_t n = 0;
            return readPlainString(s, n);
        }
        if (p[pos] == '{') {
            ++pos;
            if (consume('}')) return true;
            for (;;) {
                const char* k = nullptr; std::size_t kn = 0;
                if (!readPlainString(k, kn) || isForbiddenPermissionKey(k, kn) || !consume(':')) return false;
                if (!skipValue(depth + 1)) return false;
                if (consume(',')) continue;
                return consume('}');
            }
        }
        if (p[pos] == '[') {
            ++pos;
            if (consume(']')) return true;
            for (;;) {
                if (!skipValue(depth + 1)) return false;
                if (consume(',')) continue;
                return consume(']');
            }
        }
        std::int64_t dummy = 0;
        if (readInt64(dummy)) return true;
        if (pos + 4 <= len && std::memcmp(p + pos, "true", 4) == 0) { pos += 4; return true; }
        if (pos + 5 <= len && std::memcmp(p + pos, "false", 5) == 0) { pos += 5; return true; }
        if (pos + 4 <= len && std::memcmp(p + pos, "null", 4) == 0) { pos += 4; return true; }
        return false;
    }
};

const char* kindToStr(ResourceKindId k, const char* fallback) {
    switch (k) {
    case ResourceKindId::Temperature: return "temperature";
    case ResourceKindId::Humidity: return "humidity";
    case ResourceKindId::Light: return "light";
    case ResourceKindId::Cover: return "cover";
    case ResourceKindId::Presence: return "presence";
    case ResourceKindId::Alarm: return "alarm";
    case ResourceKindId::Setpoint: return "setpoint";
    case ResourceKindId::Tilt: return "tilt";
    case ResourceKindId::Input: return "input";
    case ResourceKindId::NodeHealth: return "node_health";
    default: return fallback;
    }
}

const char* qualityToStr(Quality q) {
    switch (q) {
    case Quality::VALID: return "VALID";
    case Quality::STALE: return "STALE";
    case Quality::UNSYNCED: return "UNSYNCED";
    default: return "INVALID";
    }
}

}  // namespace

Status validateAndParseDescriptorJson(ByteSpan jsonBytes, ISecurityCrypto& crypto,
                                      ParsedDescriptor& out) {
    out = {};
    if (!jsonBytes.data || jsonBytes.size == 0 || jsonBytes.size > kMaxDescriptorBytes) {
        return Status::Invalid;
    }
    JsonCursor c{jsonBytes.data, jsonBytes.size, 0};
    if (!c.consume('{')) return Status::Invalid;

    bool hasSchema = false, hasNode = false, hasBoot = false, hasRev = false, hasFw = false,
         hasHash = false, hasRoom = false, hasLabel = false, hasRes = false;

    if (c.consume('}')) return Status::Invalid;
    for (;;) {
        const char* k = nullptr; std::size_t kn = 0;
        if (!c.readPlainString(k, kn) || isForbiddenPermissionKey(k, kn) || !c.consume(':')) {
            return Status::Invalid;
        }
        auto keyIs = [&](const char* name) { return std::strlen(name) == kn && std::memcmp(k, name, kn) == 0; };

        if (keyIs("schema_version")) {
            if (hasSchema) return Status::Invalid;
            std::int64_t v = 0;
            if (!c.readInt64(v) || v != 1) return Status::Invalid;
            out.schemaVersion = 1;
            hasSchema = true;
        } else if (keyIs("node_id")) {
            if (hasNode) return Status::Invalid;
            const char* s = nullptr; std::size_t sn = 0; std::uint64_t nid = 0;
            if (!c.readPlainString(s, sn) || !parseU64Decimal(s, sn, nid) ||
                nid == 0 || nid >= 65535) return Status::Invalid;
            out.nodeId = NodeId(nid);
            hasNode = true;
        } else if (keyIs("boot_id")) {
            if (hasBoot) return Status::Invalid;
            const char* s = nullptr; std::size_t sn = 0; std::uint64_t bid = 0;
            if (!c.readPlainString(s, sn) || !parseU64Decimal(s, sn, bid) || bid == 0) return Status::Invalid;
            out.bootId = bid;
            hasBoot = true;
        } else if (keyIs("descriptor_revision")) {
            if (hasRev) return Status::Invalid;
            std::int64_t v = 0;
            if (!c.readInt64(v) || v <= 0 || v > 0xffffffffll) return Status::Invalid;
            out.descriptorRevision = std::uint32_t(v);
            hasRev = true;
        } else if (keyIs("firmware_version")) {
            if (hasFw) return Status::Invalid;
            const char* s = nullptr; std::size_t sn = 0;
            if (!c.readPlainString(s, sn) || sn == 0 || !copySafeCStr(out.firmwareVersion.data(), out.firmwareVersion.size(), s, sn)) {
                return Status::Invalid;
            }
            hasFw = true;
        } else if (keyIs("config_hash")) {
            if (hasHash) return Status::Invalid;
            const char* s = nullptr; std::size_t sn = 0;
            if (!c.readPlainString(s, sn) || sn == 0 || !copySafeCStr(out.configHash.data(), out.configHash.size(), s, sn)) {
                return Status::Invalid;
            }
            hasHash = true;
        } else if (keyIs("room_id")) {
            if (hasRoom) return Status::Invalid;
            const char* s = nullptr; std::size_t sn = 0;
            if (!c.readPlainString(s, sn) || sn == 0 || !copySafeCStr(out.roomId.data(), out.roomId.size(), s, sn)) {
                return Status::Invalid;
            }
            hasRoom = true;
        } else if (keyIs("label")) {
            if (hasLabel) return Status::Invalid;
            const char* s = nullptr; std::size_t sn = 0;
            if (!c.readPlainString(s, sn) || sn == 0 || sn > kMaxLabelBytes ||
                !copySafeCStr(out.label.data(), out.label.size(), s, sn)) {
                return Status::Invalid;
            }
            hasLabel = true;
        } else if (keyIs("resources")) {
            if (hasRes || !c.consume('[')) return Status::Invalid;
            hasRes = true;
            if (!c.consume(']')) {
                for (;;) {
                    if (out.resourceCount >= kMaxResources || !c.consume('{')) return Status::Invalid;
                    ResourceDescriptor r{};
                    bool rId = false, rProv = false, rKind = false, rLabel = false, rDesc = false,
                         rUnit = false, rScale = false, rMin = false, rMax = false, rAcc = false,
                         rAct = false, rQual = false;
                    if (c.consume('}')) return Status::Invalid;
                    for (;;) {
                        const char* rk = nullptr; std::size_t rkn = 0;
                        if (!c.readPlainString(rk, rkn) || isForbiddenPermissionKey(rk, rkn) || !c.consume(':')) {
                            return Status::Invalid;
                        }
                        auto rIs = [&](const char* nm) { return std::strlen(nm) == rkn && std::memcmp(rk, nm, rkn) == 0; };
                        if (rIs("resource_id")) {
                            if (rId) return Status::Invalid;
                            const char* s = nullptr; std::size_t sn = 0; std::uint64_t rid = 0;
                            if (!c.readPlainString(s, sn) || !parseU64Decimal(s, sn, rid) ||
                                rid == 0 || rid > 0xffffffffull) return Status::Invalid;
                            r.resourceId = ResourceId(rid);
                            rId = true;
                        } else if (rIs("provider_id")) {
                            if (rProv) return Status::Invalid;
                            const char* s = nullptr; std::size_t sn = 0;
                            if (!c.readPlainString(s, sn) || sn == 0 || !copySafeCStr(r.providerId.data(), r.providerId.size(), s, sn)) {
                                return Status::Invalid;
                            }
                            rProv = true;
                        } else if (rIs("kind")) {
                            if (rKind) return Status::Invalid;
                            const char* s = nullptr; std::size_t sn = 0;
                            if (!c.readPlainString(s, sn) || sn == 0 || !copySafeCStr(r.kindName.data(), r.kindName.size(), s, sn)) {
                                return Status::Invalid;
                            }
                            r.kind = parseKind(s, sn);
                            r.unknownKind = (r.kind == ResourceKindId::Unknown);
                            rKind = true;
                        } else if (rIs("label")) {
                            if (rLabel) return Status::Invalid;
                            const char* s = nullptr; std::size_t sn = 0;
                            if (!c.readPlainString(s, sn) || sn == 0 || sn > kMaxLabelBytes ||
                                !copySafeCStr(r.label.data(), r.label.size(), s, sn)) return Status::Invalid;
                            rLabel = true;
                        } else if (rIs("description")) {
                            if (rDesc) return Status::Invalid;
                            const char* s = nullptr; std::size_t sn = 0;
                            if (!c.readPlainString(s, sn) || sn > kMaxDescriptionBytes ||
                                !copySafeCStr(r.description.data(), r.description.size(), s, sn)) return Status::Invalid;
                            rDesc = true;
                        } else if (rIs("unit")) {
                            if (rUnit) return Status::Invalid;
                            const char* s = nullptr; std::size_t sn = 0;
                            if (!c.readPlainString(s, sn) || !copySafeCStr(r.unit.data(), r.unit.size(), s, sn)) {
                                return Status::Invalid;
                            }
                            rUnit = true;
                        } else if (rIs("scale")) {
                            if (rScale) return Status::Invalid;
                            std::int64_t v = 0;
                            if (!c.readInt64(v) || v <= 0 || v > 1000000) return Status::Invalid;
                            r.scale = std::int32_t(v); rScale = true;
                        } else if (rIs("min")) {
                            if (rMin) return Status::Invalid;
                            std::int64_t v = 0;
                            if (!c.readInt64(v) || v < -2147483648ll || v > 2147483647ll) return Status::Invalid;
                            r.minValue = std::int32_t(v); rMin = true;
                        } else if (rIs("max")) {
                            if (rMax) return Status::Invalid;
                            std::int64_t v = 0;
                            if (!c.readInt64(v) || v < -2147483648ll || v > 2147483647ll) return Status::Invalid;
                            r.maxValue = std::int32_t(v); rMax = true;
                        } else if (rIs("access")) {
                            if (rAcc) return Status::Invalid;
                            const char* s = nullptr; std::size_t sn = 0;
                            if (!c.readPlainString(s, sn)) return Status::Invalid;
                            if (sn == 4 && std::memcmp(s, "read", 4) == 0) r.access = AccessMode::ReadOnly;
                            else if (sn == 10 && std::memcmp(s, "read_write", 10) == 0) r.access = AccessMode::ReadWrite;
                            else return Status::Invalid;
                            rAcc = true;
                        } else if (rIs("actions")) {
                            if (rAct || !c.consume('[')) return Status::Invalid;
                            rAct = true;
                            if (!c.consume(']')) {
                                for (;;) {
                                    const char* s = nullptr; std::size_t sn = 0; Action act{};
                                    if (!c.readPlainString(s, sn) || !parseActionName(s, sn, act)) return Status::Invalid;
                                    r.actionsMask = std::uint16_t(r.actionsMask | kActionMask(act));
                                    if (c.consume(',')) continue;
                                    if (c.consume(']')) break;
                                    return Status::Invalid;
                                }
                            }
                        } else if (rIs("quality")) {
                            if (rQual) return Status::Invalid;
                            const char* s = nullptr; std::size_t sn = 0;
                            if (!c.readPlainString(s, sn) || !parseQualityName(s, sn, r.quality)) return Status::Invalid;
                            rQual = true;
                        } else {
                            return Status::Invalid;
                        }
                        if (c.consume(',')) continue;
                        if (c.consume('}')) break;
                        return Status::Invalid;
                    }
                    if (!(rId && rProv && rKind && rLabel && rDesc && rUnit && rScale && rMin && rMax &&
                          rAcc && rAct && rQual)) {
                        return Status::Invalid;
                    }
                    if (r.unknownKind) {
                        // Unknown kind: strictly display read-only metadata, never generate write control.
                        r.access = AccessMode::ReadOnly;
                        r.actionsMask = 0;
                    } else {
                        const std::uint16_t allowMask = allowedActionsForKind(r.kind);
                        if ((r.actionsMask & ~allowMask) != 0 ||
                            (r.access == AccessMode::ReadOnly && r.actionsMask != 0) ||
                            (allowMask == 0 && r.access == AccessMode::ReadWrite) ||
                            !kindRangeValid(r.kind, r.minValue, r.maxValue)) {
                            return Status::Invalid;
                        }
                    }
                    out.resources[out.resourceCount++] = r;
                    if (c.consume(',')) continue;
                    if (c.consume(']')) break;
                    return Status::Invalid;
                }
            }
        } else {
            return Status::Invalid;  // reject unexpected top-level keys
        }
        if (c.consume(',')) continue;
        if (c.consume('}')) break;
        return Status::Invalid;
    }
    c.skipWs();
    if (c.pos != c.len || !hasSchema || !hasNode || !hasBoot || !hasRev || !hasFw || !hasHash ||
        !hasRoom || !hasLabel || !hasRes) {
        return Status::Invalid;
    }
    // Verify resource ownership & uniqueness across descriptor
    for (std::size_t i = 0; i < out.resourceCount; ++i) {
        if (resourceOwner(out.resources[i].resourceId) != out.nodeId ||
            resourceLocal(out.resources[i].resourceId) == 0) {
            return Status::Invalid;
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (out.resources[j].resourceId == out.resources[i].resourceId) return Status::Invalid;
        }
    }
    if (!crypto.sha256(jsonBytes, out.sha256Digest.data())) return Status::Unavailable;
    return Status::Ok;
}

Status DiscoveryService::begin(const DiscoveryConfig& cfg, ISecurityCrypto& crypto) {
    begun_ = false;
    hasLocal_ = false;
    local_ = {};
    localJson_ = {};
    localDigest_ = {};
    pool_ = {};
    peers_ = {};
    providers_ = {};
    diag_ = {};
    if (cfg.localNode == ids::kReserved0 || cfg.localNode == ids::kReservedFFFF ||
        !cfg.espNowTimeoutMs || !cfg.loraTimeoutMs) {
        return Status::Invalid;
    }
    cfg_ = cfg;
    crypto_ = &crypto;
    begun_ = true;
    return Status::Ok;
}

Status DiscoveryService::setLocalDescriptor(const ParsedDescriptor& desc) {
    if (!begun_) return Status::NotConfigured;
    if (desc.nodeId != cfg_.localNode || desc.bootId == 0 || desc.descriptorRevision == 0 ||
        desc.resourceCount > kMaxResources) {
        return Status::Invalid;
    }
    DescriptorBuffer buf{};
    std::size_t pos = 0;
    bool fmtOk = true;
#define HOME_M14_APPEND(...)                                                                        \
    do {                                                                                            \
        if (!fmtOk || pos >= buf.bytes.size()) {                                                    \
            fmtOk = false;                                                                          \
            break;                                                                                  \
        }                                                                                           \
        const int n_ = std::snprintf(reinterpret_cast<char*>(buf.bytes.data() + pos),              \
                                     buf.bytes.size() - pos, __VA_ARGS__);                          \
        if (n_ < 0 || pos + std::size_t(n_) >= buf.bytes.size()) {                                  \
            fmtOk = false;                                                                          \
            break;                                                                                  \
        }                                                                                           \
        pos += std::size_t(n_);                                                                     \
    } while (0)

    HOME_M14_APPEND(
        "{\"schema_version\":1,\"node_id\":\"%u\",\"boot_id\":\"%llu\",\"descriptor_revision\":%lu,"
        "\"firmware_version\":\"%s\",\"config_hash\":\"%s\",\"room_id\":\"%s\",\"label\":\"%s\",\"resources\":[",
        unsigned(desc.nodeId), static_cast<unsigned long long>(desc.bootId),
        static_cast<unsigned long>(desc.descriptorRevision),
        desc.firmwareVersion.data(), desc.configHash.data(), desc.roomId.data(), desc.label.data());
    if (!fmtOk) {
        return Status::Invalid;
    }
    for (std::size_t i = 0; i < desc.resourceCount; ++i) {
        const auto& r = desc.resources[i];
        HOME_M14_APPEND(
            "%s{\"resource_id\":\"%lu\",\"provider_id\":\"%s\",\"kind\":\"%s\","
            "\"label\":\"%s\",\"description\":\"%s\",\"unit\":\"%s\",\"scale\":%ld,"
            "\"min\":%ld,\"max\":%ld,\"access\":\"%s\",\"actions\":[",
            (i ? "," : ""), static_cast<unsigned long>(r.resourceId), r.providerId.data(),
            kindToStr(r.kind, r.kindName.data()), r.label.data(), r.description.data(),
            r.unit.data(), long(r.scale), long(r.minValue), long(r.maxValue),
            r.access == AccessMode::ReadWrite ? "read_write" : "read");
        if (!fmtOk) {
            return Status::Invalid;
        }
        bool firstAct = true;
        auto addAct = [&](Action a, const char* nm) -> bool {
            if ((r.actionsMask & kActionMask(a)) == 0) return true;
            HOME_M14_APPEND("%s\"%s\"", firstAct ? "" : ",", nm);
            firstAct = false;
            return fmtOk;
        };
        if (!addAct(Action::SET, "SET") || !addAct(Action::STOP, "STOP") ||
            !addAct(Action::ARM, "ARM") || !addAct(Action::DISARM, "DISARM") ||
            !addAct(Action::SET_THRESHOLD, "SET_THRESHOLD")) {
            return Status::Invalid;
        }
        HOME_M14_APPEND("],\"quality\":\"%s\"}", qualityToStr(r.quality));
        if (!fmtOk) {
            return Status::Invalid;
        }
    }
    HOME_M14_APPEND("]}");
#undef HOME_M14_APPEND
    if (!fmtOk) return Status::Invalid;
    buf.size = pos;

    ParsedDescriptor verified{};
    if (validate(ByteSpan(buf.bytes.data(), buf.size), verified) != Status::Ok) return Status::Invalid;
    local_ = verified;
    localJson_ = buf;
    localDigest_ = verified.sha256Digest;
    hasLocal_ = true;
    return Status::Ok;
}

Status DiscoveryService::localDescriptor(DescriptorBuffer& outJson) const {
    outJson = {};
    if (!begun_ || !hasLocal_) return Status::NotConfigured;
    outJson = localJson_;
    return Status::Ok;
}

Status DiscoveryService::digest(std::uint8_t outSha256[32]) const {
    if (!begun_ || !hasLocal_) return Status::NotConfigured;
    std::memcpy(outSha256, localDigest_.data(), 32);
    return Status::Ok;
}

Status DiscoveryService::buildDigestPayload(std::array<std::uint8_t, kDigestPayloadBytes>& out) const {
    out = {};
    if (!begun_ || !hasLocal_) return Status::NotConfigured;
    wire::put32(out.data(), local_.descriptorRevision);
    wire::put16(out.data() + 4, std::uint16_t(localJson_.size));
    std::memcpy(out.data() + 6, localDigest_.data(), 32);
    return Status::Ok;
}

Status DiscoveryService::fragmentLocalDescriptor(std::array<FragmentPayload, kMaxFragments>& outFragments,
                                                 std::size_t& outCount) const {
    outCount = 0;
    if (!begun_ || !hasLocal_) return Status::NotConfigured;
    const std::size_t total = localJson_.size;
    const std::size_t count = (total + kMaxFragmentChunk - 1) / kMaxFragmentChunk;
    if (count == 0 || count > kMaxFragments) return Status::Invalid;
    for (std::size_t i = 0; i < count; ++i) {
        auto& f = outFragments[i];
        f = {};
        const std::size_t off = i * kMaxFragmentChunk;
        const std::size_t chunk = std::min<std::size_t>(kMaxFragmentChunk, total - off);
        wire::put32(f.bytes.data(), local_.descriptorRevision);
        wire::put16(f.bytes.data() + 4, std::uint16_t(total));
        f.bytes[6] = std::uint8_t(i);
        f.bytes[7] = std::uint8_t(count);
        std::memcpy(f.bytes.data() + 8, localDigest_.data(), 32);
        std::memcpy(f.bytes.data() + kFragmentHeaderBytes, localJson_.bytes.data() + off, chunk);
        f.size = kFragmentHeaderBytes + chunk;
    }
    outCount = count;
    return Status::Ok;
}

Status DiscoveryService::validate(ByteSpan jsonBytes, ParsedDescriptor& out) const {
    if (!begun_ || !crypto_) return Status::NotConfigured;
    return validateAndParseDescriptorJson(jsonBytes, *crypto_, out);
}

DiscoveryService::ReassemblySlot* DiscoveryService::findReassembly(NodeId peer) {
    for (auto& s : pool_) if (s.inFlight && s.peer == peer) return &s;
    return nullptr;
}

void DiscoveryService::abortReassembly(ReassemblySlot& slot) { slot = {}; }

PeerDiscoveryRecord* DiscoveryService::findOrAllocPeer(NodeId peer) {
    for (auto& p : peers_) if (p.state != PeerDiscoveryState::Empty && p.peer == peer) return &p;
    for (auto& p : peers_) {
        if (p.state == PeerDiscoveryState::Empty) {
            p = {};
            p.peer = peer;
            p.state = PeerDiscoveryState::UnapprovedCandidate;
            return &p;
        }
    }
    return nullptr;
}

const PeerDiscoveryRecord* DiscoveryService::findPeer(NodeId peer) const {
    for (const auto& p : peers_) if (p.state != PeerDiscoveryState::Empty && p.peer == peer) return &p;
    return nullptr;
}

Status DiscoveryService::receiveFragment(NodeId authenticatedPeer, Route route, ByteSpan fragmentPayload,
                                         MonoMs nowMs, bool& outCompleted) {
    outCompleted = false;
    if (!begun_) return Status::NotConfigured;
    if (authenticatedPeer == ids::kReserved0 || authenticatedPeer == ids::kReservedFFFF ||
        !fragmentPayload.data || fragmentPayload.size <= kFragmentHeaderBytes ||
        fragmentPayload.size > kMaxFragmentPayload) {
        ++diag_.fragmentsRejectedFormat;
        return Status::Invalid;
    }
    const auto* b = fragmentPayload.data;
    const std::uint32_t rev = wire::get32(b);
    const std::uint16_t totalLen = wire::get16(b + 4);
    const std::uint8_t idx = b[6];
    const std::uint8_t cnt = b[7];
    const std::uint8_t* dg = b + 8;
    const std::size_t chunkLen = fragmentPayload.size - kFragmentHeaderBytes;
    const std::size_t expectedCnt = (totalLen + kMaxFragmentChunk - 1) / kMaxFragmentChunk;

    if (rev == 0 || totalLen == 0 || totalLen > kMaxDescriptorBytes || cnt == 0 || cnt > kMaxFragments ||
        cnt != expectedCnt || idx >= cnt) {
        ++diag_.fragmentsRejectedFormat;
        return Status::Invalid;
    }
    const std::size_t expectedChunk = (idx + 1 < cnt) ? kMaxFragmentChunk : (totalLen - std::size_t(idx) * kMaxFragmentChunk);
    if (chunkLen != expectedChunk) {
        ++diag_.fragmentsRejectedFormat;
        return Status::Invalid;
    }

    ReassemblySlot* slot = findReassembly(authenticatedPeer);
    if (!slot) {
        for (auto& s : pool_) if (!s.inFlight) { slot = &s; break; }
        if (!slot) {
            ++diag_.poolExhausted;
            return Status::Busy;
        }
        *slot = {};
        slot->inFlight = true;
        slot->peer = authenticatedPeer;
        slot->route = route;
        slot->revision = rev;
        slot->totalLength = totalLen;
        slot->fragmentCount = cnt;
        std::memcpy(slot->digest.data(), dg, 32);
        slot->startedAt = nowMs;
        slot->lastActivityAt = nowMs;
    } else {
        // One in-flight descriptor per peer: reject conflicting metadata or overlapping modified bytes.
        if (slot->revision != rev || slot->totalLength != totalLen || slot->fragmentCount != cnt ||
            !constantTimeEqual(slot->digest.data(), dg, 32)) {
            ++diag_.fragmentsRejectedConflict;
            abortReassembly(*slot);
            return Status::Invalid;
        }
        if (slot->received[idx]) {
            const std::size_t off = std::size_t(idx) * kMaxFragmentChunk;
            if (std::memcmp(slot->buf.data() + off, b + kFragmentHeaderBytes, chunkLen) != 0) {
                ++diag_.fragmentsRejectedConflict;
                abortReassembly(*slot);
                return Status::Invalid;
            }
            ++diag_.fragmentsAccepted;  // idempotent identical duplicate fragment
            slot->lastActivityAt = nowMs;
            return Status::Ok;
        }
    }

    const std::size_t off = std::size_t(idx) * kMaxFragmentChunk;
    std::memcpy(slot->buf.data() + off, b + kFragmentHeaderBytes, chunkLen);
    slot->received[idx] = true;
    slot->lastActivityAt = nowMs;
    ++diag_.fragmentsAccepted;

    for (std::uint8_t i = 0; i < slot->fragmentCount; ++i) {
        if (!slot->received[i]) return Status::Ok;
    }

    // All fragments received: verify SHA-256 and strict JSON schema BEFORE releasing slot.
    std::uint8_t actualDigest[32]{};
    const ByteSpan fullJson(slot->buf.data(), slot->totalLength);
    if (!crypto_->sha256(fullJson, actualDigest) ||
        !constantTimeEqual(actualDigest, slot->digest.data(), 32)) {
        ++diag_.digestMismatches;
        abortReassembly(*slot);
        return Status::SecurityUnavailable;
    }
    ParsedDescriptor parsed{};
    if (validate(fullJson, parsed) != Status::Ok || parsed.nodeId != authenticatedPeer ||
        parsed.descriptorRevision != slot->revision) {
        ++diag_.validationFailures;
        abortReassembly(*slot);
        return Status::Invalid;
    }
    PeerDiscoveryRecord* rec = findOrAllocPeer(authenticatedPeer);
    if (!rec) {
        abortReassembly(*slot);
        return Status::Full;
    }
    rec->pending = parsed;
    rec->hasPending = true;
    abortReassembly(*slot);
    ++diag_.reassembliesCompleted;
    outCompleted = true;
    return Status::Ok;
}

Status DiscoveryService::activateApprovedRevision(NodeId peer, std::uint32_t revision,
                                                  const std::uint8_t expectedDigest[32],
                                                  bool allowNodeEnrolment) {
    if (!begun_ || !expectedDigest) return Status::Invalid;
    PeerDiscoveryRecord* rec = findOrAllocPeer(peer);
    if (!rec || rec->state == PeerDiscoveryState::QuarantinedRogue || !rec->hasPending) {
        ++diag_.approvalsRejected;
        return Status::MissingPeer;
    }
    if (!allowNodeEnrolment && rec->state != PeerDiscoveryState::ApprovedActive) {
        ++diag_.approvalsRejected;
        return Status::SecurityUnavailable;
    }
    if (rec->pending.descriptorRevision != revision ||
        !constantTimeEqual(rec->pending.sha256Digest.data(), expectedDigest, 32)) {
        ++diag_.approvalsRejected;
        return Status::SecurityUnavailable;
    }

    ParsedDescriptor next = rec->pending;
    if (rec->hasActive) {
        // Flag newly introduced capabilities (never auto-bound to rules).
        for (std::size_t i = 0; i < next.resourceCount; ++i) {
            bool existed = false;
            for (std::size_t j = 0; j < rec->active.resourceCount; ++j) {
                if (rec->active.resources[j].resourceId == next.resources[i].resourceId) {
                    existed = true;
                    break;
                }
            }
            next.resources[i].newCapability = !existed;
        }
        // Preserve removed resources explicitly marked `missing = true` rather than silent disappearance.
        for (std::size_t j = 0; j < rec->active.resourceCount; ++j) {
            bool present = false;
            for (std::size_t i = 0; i < next.resourceCount; ++i) {
                if (next.resources[i].resourceId == rec->active.resources[j].resourceId) {
                    present = true;
                    break;
                }
            }
            if (!present && next.resourceCount < kMaxResources) {
                ResourceDescriptor rem = rec->active.resources[j];
                rem.missing = true;
                rem.quality = Quality::INVALID;
                rem.actionsMask = 0;
                rem.access = AccessMode::ReadOnly;
                next.resources[next.resourceCount++] = rem;
            }
        }
    }
    rec->active = next;
    rec->hasActive = true;
    rec->hasPending = false;
    rec->state = PeerDiscoveryState::ApprovedActive;
    ++diag_.approvalsSucceeded;
    return Status::Ok;
}

void DiscoveryService::markRogue(NodeId peer) {
    if (PeerDiscoveryRecord* rec = findOrAllocPeer(peer)) {
        rec->state = PeerDiscoveryState::QuarantinedRogue;
        rec->hasActive = false;
        rec->hasPending = false;
    }
}

Status DiscoveryService::setProviderHealth(NodeId parentNode, const char* providerId, Quality health,
                                           bool online, MonoMs nowMs) {
    if (!begun_ || !providerId) return Status::Invalid;
    const std::size_t n = std::strlen(providerId);
    if (n == 0 || n > kMaxIdStrBytes) return Status::Invalid;
    ProviderStatus* emptySlot = nullptr;
    for (auto& ps : providers_) {
        if (ps.parentNode == parentNode && std::strcmp(ps.providerId.data(), providerId) == 0) {
            ps.health = health; ps.online = online; ps.updatedAt = nowMs;
            return Status::Ok;
        }
        if (!emptySlot && ps.parentNode == 0) emptySlot = &ps;
    }
    if (!emptySlot) return Status::Full;
    emptySlot->parentNode = parentNode;
    std::memcpy(emptySlot->providerId.data(), providerId, n + 1);
    emptySlot->health = health;
    emptySlot->online = online;
    emptySlot->updatedAt = nowMs;
    return Status::Ok;
}

bool DiscoveryService::providerHealth(NodeId parentNode, const char* providerId, ProviderStatus& out) const {
    out = {};
    if (!begun_ || !providerId) return false;
    for (const auto& ps : providers_) {
        if (ps.parentNode == parentNode && std::strcmp(ps.providerId.data(), providerId) == 0) {
            out = ps;
            return true;
        }
    }
    return false;
}

void DiscoveryService::tick(MonoMs nowMs) {
    if (!begun_) return;
    for (auto& s : pool_) {
        if (!s.inFlight) continue;
        const Millis limit = (s.route == Route::Fallback) ? cfg_.loraTimeoutMs : cfg_.espNowTimeoutMs;
        if (nowMs >= s.startedAt && (nowMs - s.startedAt) >= limit) {
            abortReassembly(s);
            ++diag_.reassembliesTimedOut;
        }
    }
}

bool DiscoveryService::peerRecord(NodeId peer, PeerDiscoveryRecord& out) const {
    out = {};
    const PeerDiscoveryRecord* r = findPeer(peer);
    if (!r) return false;
    out = *r;
    return true;
}

}  // namespace home::discovery
