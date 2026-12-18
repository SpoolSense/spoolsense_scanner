#ifndef DEDUCTION_HOLD_BACK_H
#define DEDUCTION_HOLD_BACK_H

#include <cstddef>
#include <cstdio>
#include <cstring>

// DeductionHoldBack — grams already applied that NVS refused to take off a
// stored pending total, per NVS key. DeductionManager subtracts them from
// what it reads, so the same grams are never applied twice; the next
// successful write of the key stores the true total and drops the entry.
// RAM only: a reboot before that write loses it.
//
// The table is small, so a deduction is only started when its grams could be
// held back should their settlement fail. roomFor() counts what every other
// claim still in flight could need: one entry each, unless its key has one
// already. Those claims are counted as they are when asked, so an entry
// dropped by a good save hands its place back to the claim that needed it.
// persistAll() tries to save each held-back key's true total on its own, so
// the places come free once NVS works again, also for spools never scanned
// again: a held-back key reads as nothing pending, and no apply of its own
// would ever reach a save.
//
// Pure logic: no heap, no Arduino. The caller serialises every call.

class DeductionHoldBack {
public:
    static constexpr size_t MAX_ENTRIES = 4;
    static constexpr size_t KEY_SIZE = 16;  // NVS key, 15 chars and the NUL

    // Grams held back for the key, 0 when none.
    float grams(const char* key) const {
        const Entry* entry = find(key);
        return entry ? entry->grams : 0.0f;
    }

    bool has(const char* key) const { return find(key) != nullptr; }

    // False when there is no room: the grams may then be applied again.
    bool add(const char* key, float grams) {
        Entry* entry = find(key);
        if (entry) {
            entry->grams += grams;
            return true;
        }
        for (Entry& slot : entries_) {
            if (slot.key[0] != '\0') continue;
            snprintf(slot.key, sizeof(slot.key), "%s", key);
            slot.grams = grams;
            return true;
        }
        return false;
    }

    // The stored total is the true one again.
    void drop(const char* key) {
        Entry* entry = find(key);
        if (entry) entry->key[0] = '\0';
    }

    // Calls persist(key, grams held back) for each entry; one that returns
    // true has had its true total saved and is dropped. Returns how many went.
    template <typename Persist> size_t persistAll(Persist persist) {
        size_t dropped = 0;
        for (Entry& entry : entries_) {
            if (entry.key[0] == '\0' || !persist(static_cast<const char*>(entry.key), entry.grams)) continue;
            entry.key[0] = '\0';
            dropped++;
        }
        return dropped;
    }

    // Whether a claim for `key` may start: activeKeys are the keys of the
    // claims in flight, this one not among them.
    bool roomFor(const char* key, const char (*activeKeys)[KEY_SIZE], size_t activeCount) const {
        if (has(key)) return true;
        size_t free = 0;
        for (const Entry& slot : entries_) {
            if (slot.key[0] == '\0') free++;
        }
        size_t needed = 0;
        for (size_t i = 0; i < activeCount; i++) {
            if (!has(activeKeys[i])) needed++;
        }
        return free > needed;
    }

private:
    struct Entry {
        char key[KEY_SIZE];
        float grams;
    };

    Entry entries_[MAX_ENTRIES] = {};

    const Entry* find(const char* key) const {
        for (const Entry& entry : entries_) {
            if (entry.key[0] != '\0' && strcmp(entry.key, key) == 0) return &entry;
        }
        return nullptr;
    }

    Entry* find(const char* key) {
        return const_cast<Entry*>(static_cast<const DeductionHoldBack*>(this)->find(key));
    }
};

#endif  // DEDUCTION_HOLD_BACK_H
