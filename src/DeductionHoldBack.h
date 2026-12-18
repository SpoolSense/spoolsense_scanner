#ifndef DEDUCTION_HOLD_BACK_H
#define DEDUCTION_HOLD_BACK_H

#include <cstddef>
#include <cstdio>
#include <cstring>

// DeductionHoldBack — the pending total a key must end up with in NVS, for
// keys whose settlement NVS refused after the grams were applied. While a
// key is held, its held total is the true one and NVS is not read for it,
// so the same grams are never applied twice. RAM only: a reboot before the
// next good write loses it.
//
// A held total is absolute, never a difference against what NVS holds: a
// write can land and still report a failure (ESP-IDF writes the new value
// before it removes the old one), and writing the same absolute total again
// is harmless where subtracting again is not. Only when the stored total
// could not be read at all are the grams kept as a difference, and they
// become an absolute total at the first good read, before any write.
//
// The table is small, so a deduction is only started when its grams could be
// held back should their settlement fail. roomFor() counts what every other
// claim still in flight could need: one entry each, unless its key has one
// already. Those claims are counted as they are when asked, so an entry
// dropped by a good save hands its place back to the claim that needed it.
// persistAll() saves each held total on its own, so the places come free
// once NVS works again, also for spools never scanned again.
//
// Read: bool(const char* key, float* stored), a missing key reads as 0.
// Write: bool(const char* key, float total), a total <= 0 erases the key.
//
// Pure logic: no heap, no Arduino. The caller serialises every call.

class DeductionHoldBack {
public:
    static constexpr size_t MAX_ENTRIES = 4;
    static constexpr size_t KEY_SIZE = 16;  // NVS key, 15 chars and the NUL

    struct Settled {
        enum class Outcome { Saved, Held, NoRoom };
        Outcome outcome;
        bool known;       // false: the stored total could not be read
        float remainder;  // the true total after the settlement, when known
    };

    bool has(const char* key) const { return find(key) != nullptr; }

    // The true pending total, false when it could not be read.
    template <typename Read> bool total(const char* key, Read read, float* out) {
        Entry* entry = find(key);
        if (!entry || !entry->known) {
            float stored = 0.0f;
            if (!read(key, &stored)) return false;
            if (!entry) {
                *out = atLeastZero(stored);
                return true;
            }
            entry->value = atLeastZero(stored - entry->value);
            entry->known = true;
        }
        *out = atLeastZero(entry->value);
        return true;
    }

    // For a read that takes a failure as 0: the held total when there is
    // one, else what was read less the grams kept as a difference.
    float lenientTotal(const char* key, float stored) const {
        const Entry* entry = find(key);
        if (!entry) return atLeastZero(stored);
        return atLeastZero(entry->known ? entry->value : stored - entry->value);
    }

    // Adds grams to the true total and saves it. On a failure a held total
    // stays what it was, so the caller's retry adds the grams only once.
    template <typename Read, typename Write>
    bool store(const char* key, float grams, Read read, Write write, float* totalOut) {
        float base = 0.0f;
        if (!total(key, read, &base)) return false;
        *totalOut = base + grams;
        if (!write(key, *totalOut)) return false;
        drop(key);
        return true;
    }

    // Takes grams already applied off the true total and saves the rest.
    template <typename Read, typename Write>
    Settled settle(const char* key, float applied, Read read, Write write) {
        Settled result{Settled::Outcome::Saved, false, 0.0f};
        float latest = 0.0f;
        result.known = total(key, read, &latest);
        bool held;
        if (result.known) {
            result.remainder = atLeastZero(latest - applied);
            if (write(key, result.remainder)) {
                drop(key);
                return result;
            }
            held = holdTotal(key, result.remainder);
        } else {
            held = holdGrams(key, applied);
        }
        result.outcome = held ? Settled::Outcome::Held : Settled::Outcome::NoRoom;
        return result;
    }

    // Saves each held total it can and frees its place. Returns how many went.
    template <typename Read, typename Write> size_t persistAll(Read read, Write write) {
        size_t dropped = 0;
        for (Entry& entry : entries_) {
            if (entry.key[0] == '\0') continue;
            float ignored = 0.0f;
            if (!total(entry.key, read, &ignored) || !write(static_cast<const char*>(entry.key), entry.value)) continue;
            entry.key[0] = '\0';
            dropped++;
        }
        return dropped;
    }

    // The true total of the key, false when there is no room.
    bool holdTotal(const char* key, float total) {
        Entry* entry = find(key);
        if (!entry) entry = claimSlot(key);
        if (!entry) return false;
        entry->known = true;
        entry->value = atLeastZero(total);
        return true;
    }

    // Applied grams to take off a stored total that could not be read.
    bool holdGrams(const char* key, float grams) {
        Entry* entry = find(key);
        if (entry) {
            entry->value = entry->known ? atLeastZero(entry->value - grams) : entry->value + grams;
            return true;
        }
        entry = claimSlot(key);
        if (!entry) return false;
        entry->known = false;
        entry->value = grams;
        return true;
    }

    // The stored total is the true one again.
    void drop(const char* key) {
        Entry* entry = find(key);
        if (entry) entry->key[0] = '\0';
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
        bool known;   // value is the true total; else grams to take off the stored one
        float value;
    };

    Entry entries_[MAX_ENTRIES] = {};

    static float atLeastZero(float grams) { return grams > 0.0f ? grams : 0.0f; }

    Entry* claimSlot(const char* key) {
        for (Entry& slot : entries_) {
            if (slot.key[0] != '\0') continue;
            snprintf(slot.key, sizeof(slot.key), "%s", key);
            return &slot;
        }
        return nullptr;
    }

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
