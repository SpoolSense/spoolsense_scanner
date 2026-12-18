#ifndef BAMBU_USAGE_TRACKER_H
#define BAMBU_USAGE_TRACKER_H

#include "BambuFeedSwaps.h"
#include "BambuGcodeUsage.h"
#include "BambuTray.h"

#include <cstddef>
#include <cstdint>

// BambuUsageTracker — adds up the grams each tray has used as a print moves
// through its layers (issue #386).
//
// It walks the table from BambuGcodeUsage. The printer reports layer_num as
// the layer it is printing now, counted from 1, so the rows of table layer
// (layer_num - 1) are still being printed and only the rows below it are
// booked. A finished print books every row. A stopped print books the layer
// it stopped in as well: a spool that reads a little low is better than one
// that runs out early.
//
// Grams of a filament with no known tray go to unmappedGrams() and are never
// booked on a tray. A filament whose tray was swapped for a backup tray
// (BambuFeedSwaps) is booked on the tray that fed each row; a row whose tray
// the swaps no longer know (after a switch they could not keep) goes to
// uncertainGrams(), never to a tray. Pure logic: no
// heap, no Arduino. The caller keeps the row buffer and the swaps alive while
// the tracker is in use; swaps noted later count for the rows not yet booked.

class BambuUsageTracker {
public:
    static constexpr size_t MAX_FILAMENTS = BambuGcodeUsage::MAX_FILAMENTS;
    static constexpr size_t MAX_TRAYS = 16;

    // filamentSlots[i] is the tray planned for gcode filament i; swaps, when
    // given, are the trays that took over since.
    void begin(const BambuUsageRow* rows, size_t rowCount,
               const BambuSlot* filamentSlots, size_t filamentCount, const BambuFeedSwaps* swaps = nullptr) {
        rows_ = rows;
        swaps_ = swaps;
        rowCount_ = rowCount;
        next_ = 0;
        trayCount_ = 0;
        unmapped_ = 0.0;
        uncertain_ = 0.0;
        closed_ = false;
        filamentCount_ = filamentCount < MAX_FILAMENTS ? filamentCount : MAX_FILAMENTS;
        for (size_t i = 0; i < filamentCount_; i++) filamentSlots_[i] = filamentSlots[i];
    }

    void onLayer(int layerNum) {
        if (closed_ || layerNum < 1) return;
        bookBelow(static_cast<uint32_t>(layerNum - 1));
    }

    void onFinished() {
        if (closed_) return;
        bookBelow(UINT32_MAX);
        closed_ = true;
    }

    void onStopped(int layerNum) {
        if (closed_) return;
        if (layerNum >= 1) bookBelow(static_cast<uint32_t>(layerNum));
        closed_ = true;
    }

    bool closed() const { return closed_; }
    size_t rowsBooked() const { return next_; }

    size_t trayCount() const { return trayCount_; }
    BambuSlot tray(size_t i) const { return i < trayCount_ ? trays_[i].slot : BambuTray::none(); }
    float trayGrams(size_t i) const { return i < trayCount_ ? static_cast<float>(trays_[i].grams) : 0.0f; }

    float gramsFor(const BambuSlot& slot) const {
        for (size_t i = 0; i < trayCount_; i++) {
            if (BambuTray::same(trays_[i].slot, slot)) return static_cast<float>(trays_[i].grams);
        }
        return 0.0f;
    }

    float unmappedGrams() const { return static_cast<float>(unmapped_); }
    // Booked rows of a filament that switched trays more often than the swaps could keep.
    float uncertainGrams() const { return static_cast<float>(uncertain_); }

    // What the tray had used when the printer reported layerNum, by the same
    // rule as onLayer() and read from the whole table, whatever has been
    // booked so far. INT32_MAX gives the tray's whole table.
    float gramsBefore(const BambuSlot& slot, int32_t layerNum) const {
        if (layerNum < 1) return 0.0f;
        const uint32_t limit = static_cast<uint32_t>(layerNum - 1);
        double grams = 0.0;
        for (size_t i = 0; i < rowCount_ && rows_[i].layer < limit; i++) {
            if (BambuTray::same(trayOf(rows_[i]), slot)) grams += rows_[i].grams;
        }
        return static_cast<float>(grams);
    }

private:
    struct TrayTotal {
        BambuSlot slot;
        double grams;
    };

    const BambuUsageRow* rows_ = nullptr;
    const BambuFeedSwaps* swaps_ = nullptr;
    size_t rowCount_ = 0;
    size_t next_ = 0;

    BambuSlot filamentSlots_[MAX_FILAMENTS] = {};
    size_t filamentCount_ = 0;

    TrayTotal trays_[MAX_TRAYS] = {};
    size_t trayCount_ = 0;
    double unmapped_ = 0.0;
    double uncertain_ = 0.0;
    bool closed_ = false;

    void bookBelow(uint32_t layerLimit) {
        while (next_ < rowCount_ && rows_[next_].layer < layerLimit) {
            book(rows_[next_]);
            next_++;
        }
    }

    BambuSlot trayOf(const BambuUsageRow& row) const {
        if (row.filament >= filamentCount_) return BambuTray::none();
        const BambuSlot& planned = filamentSlots_[row.filament];
        return swaps_ ? swaps_->trayFor(row.filament, planned, row.layer) : planned;
    }

    void book(const BambuUsageRow& row) {
        if (swaps_ && swaps_->uncertain(row.layer)) {
            uncertain_ += row.grams;
            return;
        }
        const BambuSlot slot = trayOf(row);
        if (!slot.valid) {
            unmapped_ += row.grams;
            return;
        }
        for (size_t i = 0; i < trayCount_; i++) {
            if (BambuTray::same(trays_[i].slot, slot)) {
                trays_[i].grams += row.grams;
                return;
            }
        }
        if (trayCount_ >= MAX_TRAYS) {
            unmapped_ += row.grams;
            return;
        }
        trays_[trayCount_++] = {slot, row.grams};
    }
};

#endif // BAMBU_USAGE_TRACKER_H
