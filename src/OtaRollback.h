#pragma once

#include <cstdint>

// Decisions for confirming a new OTA image and reporting a rollback. No
// Arduino or IDF includes, so the native tests build this header.

// Mirror esp_ota_img_states_t; main.cpp static_asserts the match.
constexpr uint32_t OTA_STATE_PENDING_VERIFY = 0x1;
constexpr uint32_t OTA_STATE_INVALID = 0x3;
constexpr uint32_t OTA_STATE_ABORTED = 0x4;

// One of the two boot records in the otadata partition.
struct OtaBootRecord {
    bool valid;      // sequence is set and its CRC matches
    uint32_t seq;    // higher = written by a later update
    uint32_t state;
};

// The scanner can read tags and the web UI (and with it OTA) is reachable.
inline bool otaBootHealthy(bool scanTaskStarted, bool webServerStarted,
                           bool wifiConnected, bool apActive) {
    return scanTaskStarted && webServerStarted && (wifiConnected || apActive);
}

enum class OtaVerifyAction : uint8_t {
    None,      // not the first boot of an update
    Confirm,   // keep the new image
    Withhold,  // leave it pending; the bootloader rolls back on the next reset
};

inline OtaVerifyAction otaVerifyAction(bool stateKnown, uint32_t runningState, bool healthy) {
    if (!stateKnown || runningState != OTA_STATE_PENDING_VERIFY) {
        return OtaVerifyAction::None;
    }
    return healthy ? OtaVerifyAction::Confirm : OtaVerifyAction::Withhold;
}

// A new OTA write targets the alternate slot, which is the rollback firmware
// while the running image is still pending verification; an interrupted
// upload would corrupt it. Refuse updates then. An unknown state cannot
// prove the hazard, so it allows the update.
inline bool otaUpdateAllowed(bool stateKnown, uint32_t runningState) {
    return !stateKnown || runningState != OTA_STATE_PENDING_VERIFY;
}

// True when the newest boot record is marked failed: the last update was
// rejected and the bootloader fell back. An older failed record under a newer
// good one is a superseded image, not a rollback.
inline bool otaLastUpdateRolledBack(const OtaBootRecord& a, const OtaBootRecord& b) {
    const OtaBootRecord* newest = nullptr;
    if (a.valid) newest = &a;
    if (b.valid && (newest == nullptr || b.seq > newest->seq)) newest = &b;
    return newest != nullptr &&
           (newest->state == OTA_STATE_ABORTED || newest->state == OTA_STATE_INVALID);
}
