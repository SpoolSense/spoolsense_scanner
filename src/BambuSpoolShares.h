#ifndef BAMBU_SPOOL_SHARES_H
#define BAMBU_SPOOL_SHARES_H

#include "BambuTray.h"
#include "BambuTrayLinks.h"
#include "BambuUsageTracker.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

// BambuSpoolShares — splits a tray's grams between the spools that supplied
// them when the tray's link changed during a print (issue #389).
//
// Usage is counted per tray. When a tray gets another spool, loses its spool
// or gets it back while a print is followed, the spool linked until then is
// noted with the layer the printer had reached. At settlement the tray's
// grams are cut at those layers: each earlier spool gets what the tray used
// up to its cut, the spool linked at the end gets the rest. A tray whose link
// never changed gets one share, as before. A tray that had no link before a
// change has its earlier grams given to no spool: nobody knows whose they are.
//
// A cut follows BambuUsageTracker: while layer n prints, only the rows of the
// layers below n - 1 are used. A change made after the print ended, while
// its table was still on its way, is noted at AFTER_END: the spool that was
// in the tray when the print ended gets all of the tray's grams.
//
// The history is bounded. A tray with a change that found no room is
// uncertain: its shares up to its last noted cut still go out, the grams
// after that cut go to no spool, since nobody knows any more whose they are.
//
// Pure logic: no heap, no Arduino.

class BambuSpoolShares {
public:
    static constexpr size_t MAX_CHANGES = 2 * BambuUsageTracker::MAX_TRAYS;
    static constexpr int32_t AFTER_END = INT32_MAX;

    void clear() {
        count_ = 0;
        uncertainCount_ = 0;
        allUncertain_ = false;
    }

    // Notes every tray whose spool differs between the two tables, at the
    // printer's layer. False when a change found no room: that tray is
    // uncertain from then on.
    bool noteChanges(const BambuTrayLinks& before, const BambuTrayLinks& after, int32_t layer) {
        bool ok = true;
        for (size_t i = 0; i < before.count(); i++) {
            const BambuTrayLink link = before.link(i);
            if (strcmp(after.spoolFor(link.slot).uid, link.spool.uid) != 0) ok = add(link.slot, link.spool, layer) && ok;
        }
        for (size_t i = 0; i < after.count(); i++) {
            const BambuTrayLink link = after.link(i);
            if (!before.spoolFor(link.slot).known()) ok = add(link.slot, BambuTrayLinks::noSpool(), layer) && ok;
        }
        return ok;
    }

    size_t count() const { return count_; }
    bool dropped() const { return allUncertain_ || uncertainCount_ > 0; }

    // A change of this tray found no room in the history.
    bool uncertain(const BambuSlot& slot) const {
        if (allUncertain_) return slot.valid;
        for (size_t i = 0; i < uncertainCount_; i++) {
            if (BambuTray::same(uncertain_[i], slot)) return true;
        }
        return false;
    }

    // Calls give(const BambuSpool&, float grams) for each spool that supplied
    // the tray's total, oldest first, and last for `last`, the spool linked
    // at the end. Shares of 0 g are left out. Returns the grams of an
    // uncertain tray after its last noted cut, given to nobody; the shares
    // and that remainder add up to total.
    template <typename Give>
    float split(const BambuUsageTracker& tracker, const BambuSlot& slot, float total, const BambuSpool& last,
                Give give) const {
        float given = 0.0f;
        for (size_t i = 0; i < count_; i++) {
            const Change& change = changes_[i];
            if (!BambuTray::same(change.slot, slot)) continue;
            float upTo = tracker.gramsBefore(slot, change.layer);
            if (upTo > total) upTo = total;
            if (upTo <= given) continue;
            give(change.spool, upTo - given);
            given = upTo;
        }
        if (total <= given) return 0.0f;
        if (uncertain(slot)) return total - given;
        give(last, total - given);
        return 0.0f;
    }

private:
    struct Change {
        BambuSlot slot;
        BambuSpool spool;
        int32_t layer;
    };

    Change changes_[MAX_CHANGES] = {};
    size_t count_ = 0;
    BambuSlot uncertain_[BambuUsageTracker::MAX_TRAYS] = {};
    size_t uncertainCount_ = 0;
    bool allUncertain_ = false;  // a tray found no room in uncertain_ either

    bool add(const BambuSlot& slot, const BambuSpool& spool, int32_t layer) {
        if (count_ >= MAX_CHANGES) {
            markUncertain(slot);
            return false;
        }
        changes_[count_++] = {slot, spool, layer};
        return true;
    }

    void markUncertain(const BambuSlot& slot) {
        if (uncertain(slot)) return;
        if (uncertainCount_ < BambuUsageTracker::MAX_TRAYS) {
            uncertain_[uncertainCount_++] = slot;
        } else {
            allUncertain_ = true;
        }
    }
};

#endif // BAMBU_SPOOL_SHARES_H
