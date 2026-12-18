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
// The history is bounded. A switch is noted whole or not at all, and the
// first one that finds no room freezes the print: from its cut on, no row of
// any filament belongs to a tray any more, since nobody knows which tray fed
// it, and no later switch is noted. Everything before the cut stands.
//
// Pure logic: no heap, no Arduino.

class BambuFeedSwaps {
public:
    static constexpr size_t MAX_SWAPS = 8;

    void clear() {
        count_ = 0;
        frozenFrom_ = NOT_FROZEN;
    }

    size_t count() const { return count_; }
    // A switch found no room: the print is frozen from its cut on.
    bool dropped() const { return frozenFrom_ != NOT_FROZEN; }

    // The rows of table layer `tableLayer` came from trays nobody knows.
    bool uncertain(uint32_t tableLayer) const { return dropped() && tableLayer >= frozenFrom_; }

    // The tray that fed `filament` in table layer `tableLayer`; `planned` when
    // no swap covers it, not valid when the row is uncertain.
    BambuSlot trayFor(size_t filament, const BambuSlot& planned, uint32_t tableLayer) const {
        if (uncertain(tableLayer)) return BambuTray::none();
        return tracked(filament, planned, tableLayer);
    }

    // The printer feeds from `to` now and fed from `from` before, while the
    // printer is at `layer` (0 before the first). planned[i] is the tray the
    // print start gave filament i. Returns how many filaments moved to `to`.
    size_t onFeed(const BambuSlot* planned, size_t filamentCount, const BambuSlot& from, const BambuSlot& to,
                  int32_t layer) {
        if (dropped() || !to.valid || BambuTray::same(from, to)) return 0;
        bool plannedHere = false;
        for (size_t f = 0; f < filamentCount; f++) {
            if (BambuTray::same(current(f, planned[f]), to)) return 0;
            if (BambuTray::same(planned[f], to)) plannedHere = true;
        }
        if (!plannedHere && !from.valid) return 0;
        const uint32_t fromTableLayer = layer > 1 ? static_cast<uint32_t>(layer - 1) : 0;
        size_t needed = 0;
        for (size_t f = 0; f < filamentCount; f++) {
            if (moves(planned, f, plannedHere, from, to)) needed++;
        }
        if (needed == 0) return 0;
        if (count_ + needed > MAX_SWAPS) {
            frozenFrom_ = fromTableLayer;
            return 0;
        }
        for (size_t f = 0; f < filamentCount; f++) {
            if (moves(planned, f, plannedHere, from, to)) swaps_[count_++] = {static_cast<uint8_t>(f), to, fromTableLayer};
        }
        return needed;
    }

private:
    static constexpr uint32_t NOT_FROZEN = UINT32_MAX;

    struct Swap {
        uint8_t filament;
        BambuSlot to;
        uint32_t fromTableLayer;
    };

    Swap swaps_[MAX_SWAPS] = {};
    size_t count_ = 0;
    uint32_t frozenFrom_ = NOT_FROZEN;  // the first table layer whose trays nobody knows

    BambuSlot tracked(size_t filament, const BambuSlot& planned, uint32_t tableLayer) const {
        BambuSlot slot = planned;
        for (size_t i = 0; i < count_; i++) {
            if (swaps_[i].filament == filament && swaps_[i].fromTableLayer <= tableLayer) slot = swaps_[i].to;
        }
        return slot;
    }

    // The tray feeding the filament now (only asked before a freeze).
    BambuSlot current(size_t filament, const BambuSlot& planned) const {
        return tracked(filament, planned, UINT32_MAX);
    }

    // Whether this switch moves the filament: back to its planned tray, or
    // from the tray fed last to a backup tray.
    bool moves(const BambuSlot* planned, size_t f, bool plannedHere, const BambuSlot& from, const BambuSlot& to) const {
        return plannedHere ? BambuTray::same(planned[f], to) : BambuTray::same(current(f, planned[f]), from);
    }
};

#endif // BAMBU_FEED_SWAPS_H
