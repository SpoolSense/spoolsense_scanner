#ifndef BAMBU_FEED_SWAPS_H
#define BAMBU_FEED_SWAPS_H

#include "BambuGcodeUsage.h"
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
// The history is bounded. A switch is noted whole or not at all: one that
// finds no room makes the filaments it would have moved uncertain from its
// cut on. Rows of an uncertain filament from there belong to no tray, since
// nobody knows any more which tray fed them; an uncertain filament takes part
// in no later switch. The trays such a switch touched (where it went, and
// where its filaments were) stay shaky for the rest of the print: they may
// feed an uncertain filament, so a switch to one is never taken for a backup,
// and a switch that would move a filament to or from one makes that filament
// uncertain instead.
//
// Pure logic: no heap, no Arduino.

class BambuFeedSwaps {
public:
    static constexpr size_t MAX_SWAPS = 8;
    static constexpr size_t MAX_FILAMENTS = BambuGcodeUsage::MAX_FILAMENTS;

    BambuFeedSwaps() { clear(); }

    void clear() {
        count_ = 0;
        dropped_ = false;
        shakyCount_ = 0;
        allShaky_ = false;
        for (uint32_t& from : uncertainFrom_) from = CERTAIN;
    }

    size_t count() const { return count_; }
    // A switch found no room: some filament is uncertain.
    bool dropped() const { return dropped_; }

    // The rows of `filament` in table layer `tableLayer` came from a tray
    // nobody knows.
    bool uncertain(size_t filament, uint32_t tableLayer) const {
        return filament < MAX_FILAMENTS && uncertainFrom_[filament] != CERTAIN && tableLayer >= uncertainFrom_[filament];
    }

    // The tray that fed `filament` in table layer `tableLayer`; `planned` when
    // no swap covers it, not valid when the row is uncertain.
    BambuSlot trayFor(size_t filament, const BambuSlot& planned, uint32_t tableLayer) const {
        if (uncertain(filament, tableLayer)) return BambuTray::none();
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
        if (filamentCount > MAX_FILAMENTS) filamentCount = MAX_FILAMENTS;
        if (!to.valid || BambuTray::same(from, to)) return 0;
        bool plannedHere = false;
        for (size_t f = 0; f < filamentCount; f++) {
            if (BambuTray::same(current(f, planned[f]), to)) return 0;
            if (BambuTray::same(planned[f], to)) plannedHere = true;
        }
        if (!plannedHere && (!from.valid || shaky(to))) return 0;
        const uint32_t fromTableLayer = layer > 1 ? static_cast<uint32_t>(layer - 1) : 0;
        size_t needed = 0;
        for (size_t f = 0; f < filamentCount; f++) {
            if (moves(planned, f, plannedHere, from, to)) needed++;
        }
        if (needed == 0) return 0;
        const bool keep = count_ + needed <= MAX_SWAPS && !shaky(to) && !shaky(from);
        if (!keep) markShaky(to);
        for (size_t f = 0; f < filamentCount; f++) {
            if (!moves(planned, f, plannedHere, from, to)) continue;
            if (keep) {
                swaps_[count_++] = {static_cast<uint8_t>(f), to, fromTableLayer};
            } else {
                markShaky(current(f, planned[f]));
                uncertainFrom_[f] = fromTableLayer;
                dropped_ = true;
            }
        }
        return keep ? needed : 0;
    }

private:
    static constexpr uint32_t CERTAIN = UINT32_MAX;

    struct Swap {
        uint8_t filament;
        BambuSlot to;
        uint32_t fromTableLayer;
    };

    Swap swaps_[MAX_SWAPS] = {};
    size_t count_ = 0;
    bool dropped_ = false;
    uint32_t uncertainFrom_[MAX_FILAMENTS];  // CERTAIN, or the first table layer nobody knows the tray of
    BambuSlot shaky_[MAX_SWAPS] = {};
    size_t shakyCount_ = 0;
    bool allShaky_ = false;  // a tray found no room in shaky_: every tray is shaky

    bool shaky(const BambuSlot& slot) const {
        if (allShaky_) return slot.valid;
        for (size_t i = 0; i < shakyCount_; i++) {
            if (BambuTray::same(shaky_[i], slot)) return true;
        }
        return false;
    }

    void markShaky(const BambuSlot& slot) {
        if (!slot.valid || shaky(slot)) return;
        if (shakyCount_ < MAX_SWAPS) {
            shaky_[shakyCount_++] = slot;
        } else {
            allShaky_ = true;
        }
    }

    // The tray feeding the filament now; not valid once it is uncertain.
    BambuSlot current(size_t filament, const BambuSlot& planned) const {
        return trayFor(filament, planned, UINT32_MAX);
    }

    // Whether this switch moves the filament: back to its planned tray, or
    // from the tray fed last to a backup tray.
    bool moves(const BambuSlot* planned, size_t f, bool plannedHere, const BambuSlot& from, const BambuSlot& to) const {
        if (uncertainFrom_[f] != CERTAIN) return false;
        return plannedHere ? BambuTray::same(planned[f], to) : BambuTray::same(current(f, planned[f]), from);
    }
};

#endif // BAMBU_FEED_SWAPS_H
