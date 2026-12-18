#ifndef BAMBU_FEED_SWAPS_H
#define BAMBU_FEED_SWAPS_H

#include "BambuTray.h"

#include <cstddef>
#include <cstdint>

// BambuFeedSwaps — the trays that took over a filament during a print, when
// the AMS went on from another tray after the planned one ran out (filament
// backup, issue #389).
//
// A print plans one tray per gcode filament (ams_mapping, sent once with the
// print start). The printer does not send a new mapping when it switches to a
// backup tray; what changes is the tray that feeds the extruder. So: while a
// followed print runs, the printer starting to feed from a tray that no
// filament is fed from hands every filament of the tray it fed from last to
// that tray. Moving between the trays of a multi-colour print moves nothing,
// since each of them feeds a filament. A tray that feeds no filament now but
// was planned for some (it ran out and was refilled) takes those filaments
// back, from wherever they went; it does not take over the last tray's.
//
// A swap noted while layer n prints gives the new tray the rows of table
// layer n - 1 and later, the same cut BambuSpoolShares makes. Swaps are kept
// in the order they happened; a later one wins.
//
// Pure logic: no heap, no Arduino.

class BambuFeedSwaps {
public:
    static constexpr size_t MAX_SWAPS = 8;

    void clear() {
        count_ = 0;
        dropped_ = false;
    }

    size_t count() const { return count_; }
    // A swap found no room: its grams stay with the tray it came from.
    bool dropped() const { return dropped_; }

    // The tray that fed `filament` in table layer `tableLayer`; `planned` when no swap covers it.
    BambuSlot trayFor(size_t filament, const BambuSlot& planned, uint32_t tableLayer) const {
        BambuSlot slot = planned;
        for (size_t i = 0; i < count_; i++) {
            if (swaps_[i].filament == filament && swaps_[i].fromTableLayer <= tableLayer) slot = swaps_[i].to;
        }
        return slot;
    }

    // The printer feeds from `to` now and fed from `from` before, while the
    // printer is at `layer` (0 before the first). planned[i] is the tray the
    // print start gave filament i. Returns how many filaments moved to `to`.
    size_t onFeed(const BambuSlot* planned, size_t filamentCount, const BambuSlot& from, const BambuSlot& to,
                  int32_t layer) {
        if (!to.valid || BambuTray::same(from, to)) return 0;
        bool plannedHere = false;
        for (size_t f = 0; f < filamentCount; f++) {
            if (BambuTray::same(current(f, planned[f]), to)) return 0;
            if (BambuTray::same(planned[f], to)) plannedHere = true;
        }
        if (!plannedHere && !from.valid) return 0;
        const uint32_t fromTableLayer = layer > 1 ? static_cast<uint32_t>(layer - 1) : 0;
        size_t moved = 0;
        for (size_t f = 0; f < filamentCount; f++) {
            const bool take = plannedHere ? BambuTray::same(planned[f], to) : BambuTray::same(current(f, planned[f]), from);
            if (!take) continue;
            if (count_ >= MAX_SWAPS) {
                dropped_ = true;
                continue;
            }
            swaps_[count_++] = {static_cast<uint8_t>(f), to, fromTableLayer};
            moved++;
        }
        return moved;
    }

private:
    struct Swap {
        uint8_t filament;
        BambuSlot to;
        uint32_t fromTableLayer;
    };

    Swap swaps_[MAX_SWAPS] = {};
    size_t count_ = 0;
    bool dropped_ = false;

    BambuSlot current(size_t filament, const BambuSlot& planned) const {
        return trayFor(filament, planned, UINT32_MAX);
    }
};

#endif // BAMBU_FEED_SWAPS_H
