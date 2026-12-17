#pragma once
// Home Assistant command payload (write_tag / update_remaining over MQTT):
// optional top-level fields; an empty string counts as absent, numbers must be
// numbers, and spoolman_id must be an integer. The payload must be exactly one
// JSON object (whitespace around it is fine), and a weight outside 0..100 kg
// rejects the whole payload rather than reaching a tag write.

#include <ArduinoJson.h>
#include <cstdint>
#include <cstring>

struct ParsedHACommandPayload {
    char uid[32];
    char filament_type[16];
    char color[16];
    char manufacturer[64];
    float initial_weight_g;
    float remaining_g;
    int32_t spoolman_id;
    bool has_uid;
    bool has_filament_type;
    bool has_color;
    bool has_manufacturer;
    bool has_initial_weight_g;
    bool has_remaining_g;
    bool has_spoolman_id;
};

namespace ha_payload_detail {

// Reads a C string for deserializeJson and keeps its position: the parser
// stops right after the first JSON value, so what is left must be checked.
struct CStringReader {
    const char* p;
    int read() { return *p ? static_cast<unsigned char>(*p++) : -1; }
    size_t readBytes(char* buf, size_t n) {
        size_t i = 0;
        while (i < n && *p) buf[i++] = *p++;
        return i;
    }
};

inline bool onlyWhitespaceLeft(const char* p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return *p == '\0';
}

// Copies a non-empty string field (truncated to fit); false if absent or empty.
inline bool copyString(JsonVariantConst v, char* out, size_t outSize) {
    const char* s = v.as<const char*>();
    if (!v.is<const char*>() || s[0] == '\0') return false;
    strncpy(out, s, outSize - 1);
    out[outSize - 1] = '\0';
    return true;
}

// Above any real spool; also keeps a weight inside what a tag can encode.
constexpr float kMaxWeightG = 100000.0f;

enum class NumberField { Absent, Ok, OutOfRange };

// Both numeric fields are weights in grams: 0 (an empty spool) to kMaxWeightG.
// A number beyond float range arrives as infinity and fails the same check.
inline NumberField readWeight(JsonVariantConst v, float& out) {
    if (!v.is<float>()) return NumberField::Absent;
    const float value = v.as<float>();
    if (!(value >= 0.0f && value <= kMaxWeightG)) return NumberField::OutOfRange;
    out = value;
    return NumberField::Ok;
}

}  // namespace ha_payload_detail

// False when the payload is not exactly one JSON object, holds a weight out of
// range, or memory ran out while parsing; `out` is then in its reset state,
// with no field set. `allocator` is for tests; nullptr uses ArduinoJson's.
inline bool parseHACommandPayload(const char* payload, ParsedHACommandPayload& out,
                                  ArduinoJson::Allocator* allocator = nullptr) {
    using namespace ha_payload_detail;
    memset(&out, 0, sizeof(out));
    out.spoolman_id = -1;
    if (payload == nullptr) return false;

    // Keep only the fields read below, so the document's size does not
    // depend on whatever else a payload carries. Skipped values are checked
    // loosely: ArduinoJson lets an empty slot in a skipped array ([1,,2]) pass
    JsonDocument filter = allocator ? JsonDocument(allocator) : JsonDocument();
    for (const char* key : {"uid", "filament_type", "color", "manufacturer",
                            "initial_weight_g", "remaining_g", "spoolman_id"}) {
        filter[key] = true;
    }
    // A key that did not fit would be filtered out, and parsing would still
    // succeed without it (a dropped uid would fall back to the topic's)
    if (filter.overflowed()) return false;

    CStringReader reader{payload};
    JsonDocument doc = allocator ? JsonDocument(allocator) : JsonDocument();
    if (deserializeJson(doc, reader, DeserializationOption::Filter(filter))) return false;
    if (!onlyWhitespaceLeft(reader.p)) return false;
    if (!doc.is<JsonObjectConst>()) return false;

    const NumberField initial = readWeight(doc["initial_weight_g"], out.initial_weight_g);
    const NumberField remaining = readWeight(doc["remaining_g"], out.remaining_g);
    if (initial == NumberField::OutOfRange || remaining == NumberField::OutOfRange) {
        memset(&out, 0, sizeof(out));
        out.spoolman_id = -1;
        return false;
    }
    out.has_initial_weight_g = initial == NumberField::Ok;
    out.has_remaining_g = remaining == NumberField::Ok;

    out.has_uid = copyString(doc["uid"], out.uid, sizeof(out.uid));
    out.has_filament_type = copyString(doc["filament_type"], out.filament_type, sizeof(out.filament_type));
    out.has_color = copyString(doc["color"], out.color, sizeof(out.color));
    out.has_manufacturer = copyString(doc["manufacturer"], out.manufacturer, sizeof(out.manufacturer));
    if (doc["spoolman_id"].is<int32_t>()) {
        out.spoolman_id = doc["spoolman_id"].as<int32_t>();
        out.has_spoolman_id = true;
    }
    return true;
}
