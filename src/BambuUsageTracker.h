#ifndef BAMBU_USAGE_TRACKER_H
#define BAMBU_USAGE_TRACKER_H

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
// booked on a tray. Pure logic: no heap, no Arduino. The caller keeps the row
// buffer alive while the tracker is in use.

class BambuUsageTracker {
public:
    static constexpr size_t MAX_FILAMENTS = BambuGcodeUsage::MAX_FILAMENTS;
    static constexpr size_t MAX_TRAYS = 16;

    // filamentSlots[i] is the tray that feeds gcode filament i.
    void begin(const BambuUsageRow* rows, size_t rowCount,
               const BambuSlot* filamentSlots, size_t filamentCount) {
        rows_ = rows;
        rowCount_ = rowCount;
        next_ = 0;
        trayCount_ = 0;
        unmapped_ = 0.0;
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

private:
    struct TrayTotal {
        BambuSlot slot;
        double grams;
    };

    const BambuUsageRow* rows_ = nullptr;
    size_t rowCount_ = 0;
    size_t next_ = 0;

    BambuSlot filamentSlots_[MAX_FILAMENTS] = {};
    size_t filamentCount_ = 0;

    TrayTotal trays_[MAX_TRAYS] = {};
    size_t trayCount_ = 0;
    double unmapped_ = 0.0;
    bool closed_ = false;

    void bookBelow(uint32_t layerLimit) {
        while (next_ < rowCount_ && rows_[next_].layer < layerLimit) {
            book(rows_[next_]);
            next_++;
        }
    }

    void book(const BambuUsageRow& row) {
        if (row.filament >= filamentCount_ || !filamentSlots_[row.filament].valid) {
            unmapped_ += row.grams;
            return;
        }
        const BambuSlot& slot = filamentSlots_[row.filament];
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
