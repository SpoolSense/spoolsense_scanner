#ifndef BAMBU_FRAME_LOSS_H
#define BAMBU_FRAME_LOSS_H

#include <atomic>
#include <cstdint>

// BambuFrameLoss — whether the newest printer frame sent to the display was
// lost (issue #389). Every frame gets a number when it is sent. A frame that
// the queue turned away or that failed to draw marks its number lost; a frame
// that is drawn clears a loss only when it is at least as new, so an older
// frame still in the queue cannot hide that a newer one went missing.
//
// sent() and take() run on one task, lost() and drawn() on either.

class BambuFrameLoss {
public:
    // The number of the next frame; never 0.
    uint32_t sent() {
        if (++next_ == 0) next_ = 1;
        return next_;
    }

    void lost(uint32_t frame) {
        uint32_t seen = lost_.load();
        while (seen < frame && !lost_.compare_exchange_weak(seen, frame)) {
        }
    }

    void drawn(uint32_t frame) {
        uint32_t seen = lost_.load();
        while (seen != NONE && seen <= frame && !lost_.compare_exchange_weak(seen, NONE)) {
        }
    }

    // True once after a loss that no newer frame has made up for.
    bool take() { return lost_.exchange(NONE) != NONE; }

private:
    static constexpr uint32_t NONE = 0;
    uint32_t next_ = 0;
    std::atomic<uint32_t> lost_{NONE};
};

#endif  // BAMBU_FRAME_LOSS_H
