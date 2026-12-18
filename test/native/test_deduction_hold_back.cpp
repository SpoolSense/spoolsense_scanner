// Hold-back table tests — #395. Grams applied that NVS would not settle are
// held back per key; a claim only starts when its grams would find a place,
// next to what every claim already in flight could need.
#include "DeductionHoldBack.h"
#include "DeductionTracker.h"
#include <cmath>
#include <cstdio>
#include <cstring>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

using Keys = char[DeductionTracker::CAPACITY][DeductionHoldBack::KEY_SIZE];

// What DeductionManager::canHoldBack() asks, with the uids as keys.
static bool mayClaim(const DeductionHoldBack& h, const DeductionTracker& t, const char* uid) {
    const char* active[DeductionTracker::CAPACITY];
    const size_t n = t.activeUids(active, DeductionTracker::CAPACITY);
    Keys keys;
    size_t others = 0;
    for (size_t i = 0; i < n; i++) {
        if (strcmp(active[i], uid) != 0) snprintf(keys[others++], DeductionHoldBack::KEY_SIZE, "%s", active[i]);
    }
    return h.roomFor(uid, keys, others);
}

// The apply path: check, then claim, under one lock.
static bool start(DeductionHoldBack& h, DeductionTracker& t, const char* uid) {
    return mayClaim(h, t, uid) && t.claim(uid, 10.0f, DeductionTracker::State::Immediate);
}

// The claim ends, Spoolman took the grams, and NVS refused to settle them.
static bool settleRefused(DeductionHoldBack& h, DeductionTracker& t, const char* uid) {
    float snapshot = 0.0f;
    return t.resolveImmediate(uid, true, &snapshot) && h.add(uid, snapshot);
}

static void testTable() {
    DeductionHoldBack h;
    CHECK(!h.has("A") && h.grams("A") == 0.0f, "an empty table holds nothing back");
    CHECK(h.add("A", 10.0f) && h.add("A", 5.0f) && std::fabs(h.grams("A") - 15.0f) < 1e-4f, "grams add up per key");
    CHECK(h.add("B", 1.0f) && h.add("C", 1.0f) && h.add("D", 1.0f) && !h.add("E", 1.0f), "four keys fit, a fifth does not");
    h.drop("B");
    CHECK(!h.has("B") && h.add("E", 1.0f), "a good save frees the key's place");
}

// The review of be4fb01: three places used, two claims for other uids. Both
// passed the old check, and the second refused settlement found no room.
static void testLastPlaceIsReserved() {
    DeductionHoldBack h;
    DeductionTracker t;
    h.add("K1", 1.0f);
    h.add("K2", 1.0f);
    h.add("K3", 1.0f);
    CHECK(start(h, t, "A"), "one place left: the first claim starts");
    CHECK(!start(h, t, "B"), "the second waits: the last place is the first claim's");
    CHECK(start(h, t, "K1"), "a key that has a place already may still start");
    CHECK(settleRefused(h, t, "A") && settleRefused(h, t, "K1"), "both refused settlements are held back");
    CHECK(!start(h, t, "B"), "still no place for another uid");
    h.drop("K2");
    CHECK(start(h, t, "B"), "until a good save frees one");
}

static void testClaimEndsWithoutNeed() {
    DeductionHoldBack h;
    DeductionTracker t;
    h.add("K1", 1.0f);
    h.add("K2", 1.0f);
    h.add("K3", 1.0f);
    CHECK(start(h, t, "A") && !start(h, t, "B"), "A holds the last place");
    float snapshot = 0.0f;
    CHECK(t.resolveImmediate("A", true, &snapshot) && start(h, t, "B"),
          "A settled fine: the place is free again for B");
    CHECK(!start(h, t, "C"), "and B holds it now");
    t.resolveImmediate("B", false, &snapshot);
    CHECK(start(h, t, "C"), "a claim that fails gives its place back too");
}

static void testFreedKeyHandsBackItsPlace() {
    DeductionHoldBack h;
    DeductionTracker t;
    h.add("K1", 1.0f);
    h.add("K2", 1.0f);
    h.add("K3", 1.0f);
    h.add("A", 1.0f);
    CHECK(start(h, t, "A"), "A has a place already");
    h.drop("A");
    CHECK(!start(h, t, "B"), "A's place, freed by a good save, is still what A would need");
    CHECK(settleRefused(h, t, "A") && h.has("A"), "and A gets it when its settlement is refused");
}

int main() {
    printf("=== Deduction hold-back tests ===\n");
    testTable();
    testLastPlaceIsReserved();
    testClaimEndsWithoutNeed();
    testFreedKeyHandsBackItsPlace();
    printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
