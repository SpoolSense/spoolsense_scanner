#pragma once

#include <ArduinoJson.h>
#include <stdio.h>

enum class PickStampBuild : uint8_t { Ok, Unreadable, Archived, TooLarge };

// Builds the PATCH that stamps a user pick (extra.nfc_id plus
// nfc_link="user", #218) from the picked spool as GET returned it; readOk is
// false when that GET failed. The rest of SpoolmanManager treats PATCH as
// replacing the whole extra map (true before Spoolman 0.22), so the spool's
// other extras are carried along, and nothing may be sent when they could
// not be read or did not fit: a short map would wipe them. An archived spool
// is never stamped, with or without native tag support.
inline PickStampBuild buildPickStamp(bool readOk, const char* spoolJson, size_t len, const char* uid,
                                     JsonDocument& patch) {
    patch.clear();
    if (!readOk || spoolJson == nullptr) return PickStampBuild::Unreadable;
    JsonDocument spool;
    if (deserializeJson(spool, spoolJson, len) != DeserializationError::Ok) return PickStampBuild::Unreadable;
    if (!spool["id"].is<int>() || !spool["archived"].is<bool>()) return PickStampBuild::Unreadable;
    if (spool["archived"].as<bool>()) return PickStampBuild::Archived;

    JsonVariantConst extra = spool["extra"];
    if (!extra.isNull() && !extra.is<JsonObjectConst>()) return PickStampBuild::Unreadable;

    JsonObject out = patch["extra"].to<JsonObject>();
    if (out.isNull()) return PickStampBuild::TooLarge;
    for (JsonPairConst kv : extra.as<JsonObjectConst>()) {
        if (!out[kv.key()].set(kv.value())) return PickStampBuild::TooLarge;
    }
    char quotedUid[80];
    snprintf(quotedUid, sizeof(quotedUid), "\"%s\"", uid ? uid : "");
    if (!out["nfc_id"].set(quotedUid) || !out["nfc_link"].set("\"user\"")) return PickStampBuild::TooLarge;
    if (patch.overflowed()) return PickStampBuild::TooLarge;
    return PickStampBuild::Ok;
}

// ArduinoJson's String writer drops a byte whose append fails and goes on, so
// a short body can still be valid JSON ("user" turning into "ser"). A body is
// sent only when it is exactly as long as the document measures.
inline bool serializedWhole(size_t bodyLength, size_t measured) {
    return measured > 0 && bodyLength == measured;
}

template <typename Out>
inline bool serializeWhole(const JsonDocument& doc, Out& out) {
    serializeJson(doc, out);
    return serializedWhole(out.length(), measureJson(doc));
}
