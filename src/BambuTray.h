#ifndef BAMBU_TRAY_H
#define BAMBU_TRAY_H

#include <cstdint>

// BambuTray — turns the numbers a Bambu printer uses for filament sources into
// an AMS unit and a slot (issue #386).
//
// The printer names a source three ways:
//   ams_mapping2  {ams_id, slot_id} per gcode filament, in the print-start message
//   ams_mapping   one flat index per gcode filament, same message
//   snow          (ams_id << 8) | slot_id of what feeds an extruder right now
//
// Seen on a P3C with an AMS 2 Pro and an AMS 3P: the AMS 2 Pro is unit 0, the
// AMS 3P is unit 33 and its flat indexes start at 37. Units 254 and 255 are
// the external spools. Decoded: 4-slot units 0 to 3 and the external spools,
// which is Bambu's long-standing numbering, and the AMS 3P as seen on the P3C.
// Any other number (an AMS HT or AMS 3H included, until one is checked on
// hardware) gives an invalid slot, so nothing is booked on a guessed tray.

struct BambuSlot {
    uint8_t ams;   // the printer's unit id
    uint8_t slot;  // 0-based within the unit
    bool valid;
};

namespace BambuTray {

constexpr int STANDARD_UNITS = 4;
constexpr int STANDARD_SLOTS = 4;
constexpr int EXTERNAL_FIRST = 254;
constexpr int AMS_3P_UNIT = 33;
constexpr int AMS_3P_FLAT_BASE = 37;
constexpr int AMS_3P_SLOTS = 7;

inline BambuSlot none() { return {0, 0, false}; }

inline bool same(const BambuSlot& a, const BambuSlot& b) {
    return a.valid && b.valid && a.ams == b.ams && a.slot == b.slot;
}

inline int slotsInUnit(int amsId) {
    if (amsId >= 0 && amsId < STANDARD_UNITS) return STANDARD_SLOTS;
    if (amsId == AMS_3P_UNIT) return AMS_3P_SLOTS;
    if (amsId == EXTERNAL_FIRST || amsId == 255) return 1;
    return 0;
}

// An unused filament is {255, 255}. An external spool is unit 254 or 255, slot 0.
inline BambuSlot fromMapping2(int amsId, int slotId) {
    if (slotId < 0 || slotId >= slotsInUnit(amsId)) return none();
    return {static_cast<uint8_t>(amsId), static_cast<uint8_t>(slotId), true};
}

// 0xFFFF means nothing is loaded.
inline BambuSlot fromSourceId(uint32_t sourceId) {
    if (sourceId > 0xFFFF) return none();
    return fromMapping2(static_cast<int>(sourceId >> 8), static_cast<int>(sourceId & 0xFF));
}

inline BambuSlot fromFlatIndex(int flat) {
    if (flat >= 0 && flat < STANDARD_UNITS * STANDARD_SLOTS) {
        return fromMapping2(flat / STANDARD_SLOTS, flat % STANDARD_SLOTS);
    }
    if (flat >= AMS_3P_FLAT_BASE && flat < AMS_3P_FLAT_BASE + AMS_3P_SLOTS) {
        return fromMapping2(AMS_3P_UNIT, flat - AMS_3P_FLAT_BASE);
    }
    if (flat == EXTERNAL_FIRST || flat == 255) return fromMapping2(flat, 0);
    return none();
}

}  // namespace BambuTray

#endif // BAMBU_TRAY_H
