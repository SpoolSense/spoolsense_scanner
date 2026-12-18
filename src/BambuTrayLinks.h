#ifndef BAMBU_TRAY_LINKS_H
#define BAMBU_TRAY_LINKS_H

#include "BambuTray.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

// BambuTrayLinks — remembers which spool sits in which AMS tray (issue #389).
//
// The printer says how many grams a tray used; this table says whose grams
// they are. A spool gets into it in two steps: its tag is scanned, which
// stages it, and the next tray that receives a spool within STAGE_WINDOW_MS
// is taken to hold it. One scan links one tray.
//
// A link ends when its tray is emptied, or when the tray receives a spool
// that was not scanned. One exception: a spool that goes back into the tray
// it came out of within RETURN_WINDOW_MS, with no scan in between, is taken
// to be the same spool and gets its link back. That is the common case of
// pulling a spool to fix a tangle or reseat it, and the AMS makes the same
// guess: it restores the slot's previous type and colour. The scanner still
// cannot know, so after the window the tray stays unlinked. A spool is in
// one tray only, so linking it again moves it.
//
// A tray is accepted only if BambuTray knows its numbering, so the table
// never holds a link that load() would refuse after a restart. A uid is 1 to
// UID_MAX_LENGTH upper-case hex digits, as the scanner prints tag uids.
//
// Time is millis(). Elapsed time is taken as an unsigned difference, which
// stays right when the clock wraps; expireStaging() and expireRemovals() must
// run now and then so a scan or a removal left for a whole wrap (49.7 days)
// cannot look fresh again.
// A time earlier than the scan reads as long expired, so the caller must
// take nowMs at the call and make all calls from one task or under one lock.
//
// Stored form (save/load), every field written byte by byte:
//   byte 0      BLOB_VERSION
//   byte 1      number of links, 0 to MAX_LINKS
//   per link, BLOB_LINK_SIZE (23) bytes:
//     +0        AMS unit id
//     +1        slot, 0-based
//     +2..5     Spoolman id, 32 bits, low byte first; FF FF FF FF is unknown
//     +6..22    uid, 17 bytes, NUL-terminated and NUL-padded
// A full table is MAX_BLOB_SIZE = 370 bytes. The staged scan is not stored.
//
// Pure logic: no heap, no Arduino.

struct BambuSpool {
    char uid[17];        // empty when there is no spool
    int32_t spoolmanId;  // BambuTrayLinks::NO_SPOOLMAN_ID when unknown

    bool known() const { return uid[0] != '\0'; }
};

struct BambuTrayLink {
    BambuSlot slot;
    BambuSpool spool;
};

enum class BambuFillOutcome : uint8_t {
    Ignored,       // not a tray this table can hold
    UnknownSpool,  // nothing was staged; the tray has no link now
    Linked,        // the staged spool is in this tray
    Returned,      // nothing was staged; the spool that just came out of this tray is back
    TableFull,     // the staged spool could not be stored; the tray has no link
};

struct BambuFillResult {
    BambuFillOutcome outcome;
    bool changed;  // the links differ from before the call
};

class BambuTrayLinks {
public:
    static constexpr size_t MAX_LINKS = 16;
    static constexpr size_t UID_MAX_LENGTH = 16;
    static constexpr uint32_t STAGE_WINDOW_MS = 5UL * 60UL * 1000UL;
    static constexpr uint32_t RETURN_WINDOW_MS = 2UL * 60UL * 1000UL;
    static constexpr size_t MAX_REMOVALS = 4;
    static constexpr int32_t NO_SPOOLMAN_ID = -1;

    static constexpr uint8_t BLOB_VERSION = 1;
    static constexpr size_t BLOB_HEADER_SIZE = 2;
    static constexpr size_t BLOB_LINK_SIZE = 2 + 4 + UID_MAX_LENGTH + 1;
    static constexpr size_t MAX_BLOB_SIZE = BLOB_HEADER_SIZE + MAX_LINKS * BLOB_LINK_SIZE;

    static BambuSpool noSpool() {
        BambuSpool spool = {};
        spool.spoolmanId = NO_SPOOLMAN_ID;
        return spool;
    }

    // True when the scan is now staged. Never changes the links: a spool that
    // is scanned and left where it is keeps its tray. A Spoolman id below 1
    // is stored as unknown.
    bool onScan(const char* uid, int32_t spoolmanId, uint32_t nowMs) {
        const size_t length = uidLength(uid);
        if (length == 0) return false;
        setSpool(staged_, uid, length, spoolmanId);
        stagedAtMs_ = nowMs;
        // A scan means spools are being changed: no spool coming back is
        // taken to be the one that went out any more.
        for (Removal& removal : removals_) removal.active = false;
        return true;
    }

    // A tray went from empty to holding a spool. The staged scan is used up
    // even when the table is full: that spool is in the tray now, so the next
    // tray must not get it.
    BambuFillResult onTrayFilled(const BambuSlot& slot, uint32_t nowMs) {
        if (!usable(slot)) return {BambuFillOutcome::Ignored, false};
        Removal* removal = removalFor(slot, nowMs);
        if (removal) removal->active = false;
        if (!staged(nowMs)) {
            staged_ = noSpool();
            if (removal && indexOfUid(removal->link.spool.uid) == NOT_FOUND) {
                const BambuFillResult result = place(slot, removal->link.spool);
                if (result.outcome == BambuFillOutcome::Linked) return {BambuFillOutcome::Returned, result.changed};
                return result;
            }
            return {BambuFillOutcome::UnknownSpool, removeAt(indexOfSlot(slot))};
        }
        const BambuSpool spool = staged_;
        staged_ = noSpool();
        return place(slot, spool);
    }

    // The tray's spool came out. Its link ends, and is kept aside for
    // RETURN_WINDOW_MS in case the same spool goes back in.
    bool onTrayEmptied(const BambuSlot& slot, uint32_t nowMs) {
        const int at = indexOfSlot(slot);
        if (at < 0) return false;
        remember(links_[at], nowMs);
        return removeAt(at);
    }

    // The links load() gave were stored before the printer said what its
    // trays hold. Each is checked once, the first time a report says whether
    // its tray holds a spool: a tray found empty then loses its link. A spool
    // that went out while the scanner was off is not kept aside: nobody knows
    // how long ago it was. Links made since the load, and links already
    // checked, are left alone. True when a link went.
    bool reconcile(const BambuSlot& slot, bool present) {
        const int at = indexOfSlot(slot);
        if (at < 0 || !unchecked_[at]) return false;
        unchecked_[at] = false;
        return !present && removeAt(at);
    }

    // A link from load() has not been checked against its tray yet.
    bool awaitingCheck() const {
        for (size_t i = 0; i < count_; i++) {
            if (unchecked_[i]) return true;
        }
        return false;
    }

    // True when the spool is linked, or out of its tray and may come back.
    bool holds(const char* uid, uint32_t nowMs) const {
        if (uidLength(uid) == 0) return false;
        if (indexOfUid(uid) != NOT_FOUND) return true;
        for (const Removal& removal : removals_) {
            if (isOpen(removal, nowMs) && strcmp(removal.link.spool.uid, uid) == 0) return true;
        }
        return false;
    }

    // True when a staging that ran out was dropped.
    bool expireStaging(uint32_t nowMs) {
        if (!staged_.known() || staged(nowMs)) return false;
        staged_ = noSpool();
        return true;
    }

    // True when a removal whose return window ran out was dropped.
    bool expireRemovals(uint32_t nowMs) {
        bool dropped = false;
        for (Removal& removal : removals_) {
            if (removal.active && !isOpen(removal, nowMs)) {
                removal.active = false;
                dropped = true;
            }
        }
        return dropped;
    }

    bool staged(uint32_t nowMs) const {
        return staged_.known() && static_cast<uint32_t>(nowMs - stagedAtMs_) < STAGE_WINDOW_MS;
    }

    BambuSpool stagedSpool(uint32_t nowMs) const { return staged(nowMs) ? staged_ : noSpool(); }

    size_t count() const { return count_; }

    // Oldest link first; a spool that moved counts as new.
    BambuTrayLink link(size_t i) const {
        if (i < count_) return links_[i];
        return {BambuTray::none(), noSpool()};
    }

    BambuSpool spoolFor(const BambuSlot& slot) const {
        const int at = indexOfSlot(slot);
        return at >= 0 ? links_[at].spool : noSpool();
    }

    BambuSlot slotFor(const char* uid) const {
        const int at = uidLength(uid) > 0 ? indexOfUid(uid) : NOT_FOUND;
        return at >= 0 ? links_[at].slot : BambuTray::none();
    }

    size_t blobSize() const { return BLOB_HEADER_SIZE + count_ * BLOB_LINK_SIZE; }

    // Returns the bytes written, or 0 when the buffer is too small.
    size_t save(uint8_t* buffer, size_t capacity) const {
        const size_t size = blobSize();
        if (buffer == nullptr || capacity < size) return 0;
        uint8_t* p = buffer;
        *p++ = BLOB_VERSION;
        *p++ = static_cast<uint8_t>(count_);
        for (size_t i = 0; i < count_; i++) {
            const BambuTrayLink& entry = links_[i];
            *p++ = entry.slot.ams;
            *p++ = entry.slot.slot;
            const uint32_t id = static_cast<uint32_t>(entry.spool.spoolmanId);
            for (int shift = 0; shift < 32; shift += 8) *p++ = static_cast<uint8_t>(id >> shift);
            memcpy(p, entry.spool.uid, UID_MAX_LENGTH + 1);
            p += UID_MAX_LENGTH + 1;
        }
        return size;
    }

    // Replaces the links. A blob that save() could not have written is
    // refused as a whole and leaves the table empty: half a table would book
    // grams on the wrong spools. The staged scan is left alone.
    bool load(const uint8_t* buffer, size_t size) {
        count_ = 0;
        if (parse(buffer, size)) return true;
        count_ = 0;
        return false;
    }

private:
    static constexpr int NOT_FOUND = -1;

    BambuTrayLink links_[MAX_LINKS] = {};
    bool unchecked_[MAX_LINKS] = {};  // per link: loaded, and its tray not yet reported
    size_t count_ = 0;
    BambuSpool staged_ = noSpool();
    uint32_t stagedAtMs_ = 0;

    struct Removal {
        BambuTrayLink link;
        uint32_t atMs;
        bool active;
    };
    Removal removals_[MAX_REMOVALS] = {};

    static bool isOpen(const Removal& removal, uint32_t nowMs) {
        return removal.active && static_cast<uint32_t>(nowMs - removal.atMs) < RETURN_WINDOW_MS;
    }

    Removal* removalFor(const BambuSlot& slot, uint32_t nowMs) {
        for (Removal& removal : removals_) {
            if (isOpen(removal, nowMs) && BambuTray::same(removal.link.slot, slot)) return &removal;
        }
        return nullptr;
    }

    // One entry per tray; a new removal takes a free entry, else the oldest.
    void remember(const BambuTrayLink& link, uint32_t nowMs) {
        Removal* target = nullptr;
        for (Removal& removal : removals_) {
            if (removal.active && BambuTray::same(removal.link.slot, link.slot)) target = &removal;
        }
        for (size_t i = 0; !target && i < MAX_REMOVALS; i++) {
            if (!isOpen(removals_[i], nowMs)) target = &removals_[i];
        }
        if (!target) {
            target = &removals_[0];
            for (Removal& removal : removals_) {
                if (static_cast<uint32_t>(nowMs - removal.atMs) > static_cast<uint32_t>(nowMs - target->atMs)) {
                    target = &removal;
                }
            }
        }
        *target = {link, nowMs, true};
    }

    static bool isUidChar(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'); }

    // 0 when the text is not a uid. Reads at most UID_MAX_LENGTH + 1 bytes.
    static size_t uidLength(const char* uid) {
        if (uid == nullptr) return 0;
        for (size_t i = 0; i < UID_MAX_LENGTH; i++) {
            if (uid[i] == '\0') return i;
            if (!isUidChar(uid[i])) return 0;
        }
        return uid[UID_MAX_LENGTH] == '\0' ? UID_MAX_LENGTH : 0;
    }

    // The monitor reports trays of units BambuTray does not decode yet with
    // the valid flag set; those must not get in, load() refuses them.
    static bool usable(const BambuSlot& slot) {
        return slot.valid && BambuTray::fromMapping2(slot.ams, slot.slot).valid;
    }

    // Zero-fills past the uid so the stored bytes do not depend on what the
    // buffer held before.
    static void setSpool(BambuSpool& spool, const char* uid, size_t length, int32_t spoolmanId) {
        memset(spool.uid, 0, sizeof(spool.uid));
        memcpy(spool.uid, uid, length);
        spool.spoolmanId = spoolmanId >= 1 ? spoolmanId : NO_SPOOLMAN_ID;
    }

    int indexOfSlot(const BambuSlot& slot) const {
        for (size_t i = 0; i < count_; i++) {
            if (BambuTray::same(links_[i].slot, slot)) return static_cast<int>(i);
        }
        return NOT_FOUND;
    }

    int indexOfUid(const char* uid) const {
        for (size_t i = 0; i < count_; i++) {
            if (strcmp(links_[i].spool.uid, uid) == 0) return static_cast<int>(i);
        }
        return NOT_FOUND;
    }

    bool removeAt(int at) {
        if (at < 0) return false;
        count_--;
        for (size_t i = static_cast<size_t>(at); i < count_; i++) {
            links_[i] = links_[i + 1];
            unchecked_[i] = unchecked_[i + 1];
        }
        return true;
    }

    BambuFillResult place(const BambuSlot& slot, BambuSpool spool) {
        const int oldPlace = indexOfUid(spool.uid);
        // A scan made before Spoolman answered must not wipe the id the spool
        // is already known by.
        if (oldPlace >= 0 && spool.spoolmanId == NO_SPOOLMAN_ID) {
            spool.spoolmanId = links_[oldPlace].spool.spoolmanId;
        }
        int at = indexOfSlot(slot);
        if (at >= 0 && at == oldPlace) {
            const bool changed = links_[at].spool.spoolmanId != spool.spoolmanId;
            links_[at].spool = spool;
            unchecked_[at] = false;
            return {BambuFillOutcome::Linked, changed};
        }
        if (at < 0 && oldPlace < 0 && count_ >= MAX_LINKS) return {BambuFillOutcome::TableFull, false};
        if (removeAt(oldPlace)) at = indexOfSlot(slot);
        if (at < 0) at = static_cast<int>(count_++);
        links_[at] = {slot, spool};
        unchecked_[at] = false;
        return {BambuFillOutcome::Linked, true};
    }

    bool parse(const uint8_t* buffer, size_t size) {
        if (buffer == nullptr || size < BLOB_HEADER_SIZE) return false;
        if (buffer[0] != BLOB_VERSION) return false;
        const size_t links = buffer[1];
        if (links > MAX_LINKS || size != BLOB_HEADER_SIZE + links * BLOB_LINK_SIZE) return false;
        for (size_t i = 0; i < links; i++) {
            BambuTrayLink entry = {};
            if (!readLink(buffer + BLOB_HEADER_SIZE + i * BLOB_LINK_SIZE, entry)) return false;
            if (indexOfSlot(entry.slot) >= 0 || indexOfUid(entry.spool.uid) >= 0) return false;
            unchecked_[count_] = true;
            links_[count_++] = entry;
        }
        return true;
    }

    static bool readLink(const uint8_t* p, BambuTrayLink& entry) {
        entry.slot = BambuTray::fromMapping2(p[0], p[1]);
        if (!entry.slot.valid) return false;

        uint32_t id = 0;
        for (int i = 0; i < 4; i++) id |= static_cast<uint32_t>(p[2 + i]) << (8 * i);
        const bool unknownId = id == UINT32_MAX;
        if (!unknownId && (id < 1 || id > static_cast<uint32_t>(INT32_MAX))) return false;

        char uid[UID_MAX_LENGTH + 1];
        memcpy(uid, p + 6, sizeof(uid));
        const size_t length = uidLength(uid);
        if (length == 0) return false;
        for (size_t i = length; i <= UID_MAX_LENGTH; i++) {
            if (uid[i] != '\0') return false;
        }
        setSpool(entry.spool, uid, length, unknownId ? NO_SPOOLMAN_ID : static_cast<int32_t>(id));
        return true;
    }
};

static_assert(BambuTrayLinks::MAX_BLOB_SIZE == 370, "the stored size is part of the format");

#endif // BAMBU_TRAY_LINKS_H
