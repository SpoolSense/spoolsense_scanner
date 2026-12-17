#pragma once
// Tray dashboard changes. Only the main loop applies them to the live
// dashboard; other tasks send the payloads through the app queue.
#include "TrayDashboardTypes.h"
#include <stddef.h>
#include <string.h>

namespace TrayOps {

inline TrayAssignPayload makeAssign(uint8_t trayIndex, const char* uid, int32_t spoolmanId) {
    TrayAssignPayload p = {};
    p.tray_index = trayIndex;
    strncpy(p.uid, uid ? uid : "", sizeof(p.uid) - 1);
    p.uid[sizeof(p.uid) - 1] = '\0';
    p.spoolman_id = spoolmanId;
    return p;
}

enum class AssignResult : uint8_t { Assigned, IndexOutOfRange, TrayNotFound };

inline AssignResult applyAssign(TrayDashboardState& state, const TrayAssignPayload& p) {
    if (p.tray_index >= MAX_TRAYS) return AssignResult::IndexOutOfRange;
    for (uint8_t i = 0; i < state.tray_count && i < MAX_TRAYS; i++) {
        TrayData& tray = state.trays[i];
        if (tray.tray_index != p.tray_index) continue;
        strncpy(tray.uid, p.uid, sizeof(tray.uid) - 1);
        tray.uid[sizeof(tray.uid) - 1] = '\0';
        tray.spoolman_id = p.spoolman_id;
        return AssignResult::Assigned;
    }
    return AssignResult::TrayNotFound;
}

// Subtracts whole grams from a tray's dashboard weight, floored at 0.
// False when the tray is not on the dashboard.
inline bool applyDeduct(TrayDashboardState& state, const TrayDeductPayload& p) {
    for (uint8_t i = 0; i < state.tray_count && i < MAX_TRAYS; i++) {
        TrayData& tray = state.trays[i];
        if (tray.tray_index != p.tray_index) continue;
        uint16_t deduct = 0;
        if (p.grams >= 65535.0f) deduct = 65535;
        else if (p.grams > 0.0f) deduct = static_cast<uint16_t>(p.grams);
        tray.weight_g = (tray.weight_g > deduct) ? static_cast<uint16_t>(tray.weight_g - deduct) : 0;
        return true;
    }
    return false;
}

// Copies the UID assigned to a tray. False when the tray is absent or has no UID.
inline bool findUid(const TrayDashboardState& state, uint8_t trayIndex, char* out, size_t outLen) {
    if (out == nullptr || outLen == 0) return false;
    for (uint8_t i = 0; i < state.tray_count && i < MAX_TRAYS; i++) {
        const TrayData& tray = state.trays[i];
        if (tray.tray_index == trayIndex && tray.uid[0] != '\0') {
            strncpy(out, tray.uid, outLen - 1);
            out[outLen - 1] = '\0';
            return true;
        }
    }
    return false;
}

// Latest-wins handoff of a full dashboard snapshot between two tasks.
// The caller holds the tray lock around every call.
struct SnapshotSlot {
    TrayDashboardState staged = {};
    uint32_t ticket = 0;       // ticket of the staged snapshot, 0 = empty
    uint32_t lastTicket = 0;

    uint32_t stage(const TrayDashboardState& snapshot) {
        if (++lastTicket == 0) lastTicket = 1;
        staged = snapshot;
        ticket = lastTicket;
        return ticket;
    }

    // Only the newest ticket applies, so a message overtaken by a newer
    // snapshot does nothing and the final state follows arrival order.
    bool take(uint32_t forTicket, TrayDashboardState& live) {
        if (forTicket == 0 || forTicket != ticket) return false;
        live = staged;
        ticket = 0;
        return true;
    }
};

}  // namespace TrayOps
