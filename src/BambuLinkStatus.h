#ifndef BAMBU_LINK_STATUS_H
#define BAMBU_LINK_STATUS_H

#include <cstdint>

// BambuLinkStatus — turns the printer link's counters into one sentence for
// the settings page (issue #387). A wrong address, access code or serial
// number each fail in a different way, and none of them is visible without
// this: the scanner just never shows any trays.
//
// The MQTT state numbers are PubSubClient's: -4 timed out, -3 lost, -2 could
// not connect, 4 bad credentials, 5 not authorised.
//
// Pure logic: no Arduino.

namespace BambuLinkStatus {

enum class Level : uint8_t { Off, Good, Waiting, Problem };

struct Input {
    bool enabled;                 // switched on with host, serial and code all present
    bool linkStartFailed;         // the link could not start this boot: it never connects
    bool trackingStartFailed;     // the link runs, but prints are not followed
    bool connected;
    int mqttState;
    uint32_t connects;
    uint32_t failures;
    uint32_t messages;
    uint32_t msSinceConnect;      // only meaningful while connected
    uint32_t msSinceLastMessage;  // only meaningful when messages > 0
};

struct View {
    Level level;
    const char* text;
};

// A printer sends its status at least every few seconds. One with the wrong
// serial number accepts the login and then never sends anything.
constexpr uint32_t FIRST_MESSAGE_GRACE_MS = 15000;
constexpr uint32_t SILENCE_LIMIT_MS = 30000;

inline View describe(const Input& in) {
    if (!in.enabled) return {Level::Off, "The printer link is off."};
    // Both only happen at boot, when memory runs short, and last until the
    // next restart; the counters would read as an endless first attempt.
    if (in.linkStartFailed) return {Level::Problem, "The printer link is not running (out of memory)."};
    if (in.trackingStartFailed) return {Level::Problem, "Print tracking is not running (out of memory)."};
    if (in.connected) {
        if (in.messages == 0) {
            if (in.msSinceConnect < FIRST_MESSAGE_GRACE_MS) {
                return {Level::Waiting, "Connected. Waiting for the printer's first status."};
            }
            return {Level::Problem, "Connected, but the printer sends no status. Check the serial number."};
        }
        if (in.msSinceLastMessage > SILENCE_LIMIT_MS) {
            return {Level::Problem, "Connected, but the printer has stopped sending its status."};
        }
        return {Level::Good, "Connected. The printer is sending its status."};
    }
    if (in.mqttState == 4 || in.mqttState == 5) {
        return {Level::Problem, "The printer refused the access code. Check it on the printer's screen."};
    }
    if (in.connects == 0 && in.failures == 0) return {Level::Waiting, "Connecting to the printer."};
    if (in.mqttState == -2 || in.mqttState == -4) {
        return {Level::Problem, "Cannot reach the printer. Check the address, and that the printer is on."};
    }
    return {Level::Waiting, "The connection to the printer dropped. Trying again."};
}

inline const char* levelName(Level level) {
    switch (level) {
        case Level::Good: return "good";
        case Level::Waiting: return "waiting";
        case Level::Problem: return "problem";
        default: return "off";
    }
}

}  // namespace BambuLinkStatus

#endif // BAMBU_LINK_STATUS_H
