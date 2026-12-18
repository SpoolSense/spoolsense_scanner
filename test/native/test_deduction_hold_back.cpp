// Hold-back table tests — #395. A key whose settlement NVS refused after the
// grams were applied is held at the total it must end up with; a claim only
// starts when its grams would find a place, next to what every claim already
// in flight could need.
#include "DeductionHoldBack.h"
#include "DeductionTracker.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

using Keys = char[DeductionTracker::CAPACITY][DeductionHoldBack::KEY_SIZE];

static bool near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

// NVS as DeductionManager drives it: stored totals per key, a missing key
// reads as 0, a total <= 0 erases.
struct FakeNvs {
    enum class Writes { Work, Fail, LandButFail };  // LandButFail: ESP_ERR_NVS_REMOVE_FAILED
    std::map<std::string, float> stored;
    Writes writes = Writes::Work;
    bool readsFail = false;
    int writeCount = 0;

    bool read(const char* key, float* out) {
        if (readsFail) return false;
        auto it = stored.find(key);
        *out = it == stored.end() ? 0.0f : it->second;
        return true;
    }

    bool write(const char* key, float total) {
        writeCount++;
        if (writes == Writes::Fail) return false;
        if (total > 0.0f) stored[key] = total; else stored.erase(key);
        return writes == Writes::Work;
    }

    float at(const char* key) const {
        auto it = stored.find(key);
        return it == stored.end() ? 0.0f : it->second;
    }
};

#define NVS_READ [&nvs](const char* k, float* o) { return nvs.read(k, o); }
#define NVS_WRITE [&nvs](const char* k, float g) { return nvs.write(k, g); }

static DeductionHoldBack::Settled settle(DeductionHoldBack& h, FakeNvs& nvs, const char* key, float applied) {
    return h.settle(key, applied, NVS_READ, NVS_WRITE);
}

static bool store(DeductionHoldBack& h, FakeNvs& nvs, const char* key, float grams) {
    float total = 0.0f;
    return h.store(key, grams, NVS_READ, NVS_WRITE, &total);
}

static size_t persist(DeductionHoldBack& h, FakeNvs& nvs) { return h.persistAll(NVS_READ, NVS_WRITE); }

static float pending(DeductionHoldBack& h, FakeNvs& nvs, const char* key) {
    float total = -1.0f;
    return h.total(key, NVS_READ, &total) ? total : -1.0f;
}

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

// The apply path from the top: retry the held-back settlements, then check.
static bool applyStart(DeductionHoldBack& h, DeductionTracker& t, FakeNvs& nvs, const char* uid) {
    persist(h, nvs);
    return start(h, t, uid);
}

// The claim ends, Spoolman took the grams, and NVS refused to settle them.
static bool settleRefused(DeductionHoldBack& h, DeductionTracker& t, FakeNvs& nvs, const char* uid) {
    float snapshot = 0.0f;
    const FakeNvs::Writes before = nvs.writes;
    nvs.writes = FakeNvs::Writes::Fail;
    const bool held = t.resolveImmediate(uid, true, &snapshot) &&
                      settle(h, nvs, uid, snapshot).outcome == DeductionHoldBack::Settled::Outcome::Held;
    nvs.writes = before;
    return held;
}

static void testTable() {
    DeductionHoldBack h;
    CHECK(!h.has("A") && near(h.lenientTotal("A", 7.0f), 7.0f), "an empty table holds nothing back");
    CHECK(h.holdGrams("A", 10.0f) && h.holdGrams("A", 5.0f) && near(h.lenientTotal("A", 20.0f), 5.0f),
          "grams kept as a difference add up and come off what was read");
    CHECK(h.holdTotal("B", 4.0f) && near(h.lenientTotal("B", 99.0f), 4.0f), "a held total is the total");
    CHECK(h.holdTotal("C", 1.0f) && h.holdTotal("D", 1.0f) && !h.holdTotal("E", 1.0f), "four keys fit, a fifth does not");
    h.drop("B");
    CHECK(!h.has("B") && h.holdTotal("E", 1.0f), "a good save frees the key's place");
}

// The review of be4fb01: three places used, two claims for other uids. Both
// passed the old check, and the second refused settlement found no room.
static void testLastPlaceIsReserved() {
    DeductionHoldBack h;
    DeductionTracker t;
    FakeNvs nvs;
    h.holdTotal("K1", 1.0f);
    h.holdTotal("K2", 1.0f);
    h.holdTotal("K3", 1.0f);
    CHECK(start(h, t, "A"), "one place left: the first claim starts");
    CHECK(!start(h, t, "B"), "the second waits: the last place is the first claim's");
    CHECK(start(h, t, "K1"), "a key that has a place already may still start");
    CHECK(settleRefused(h, t, nvs, "A") && settleRefused(h, t, nvs, "K1"), "both refused settlements are held back");
    CHECK(!start(h, t, "B"), "still no place for another uid");
    nvs.writes = FakeNvs::Writes::Fail;
    CHECK(!applyStart(h, t, nvs, "B") && h.has("K2"), "a retry while NVS still fails keeps every place");
    nvs.writes = FakeNvs::Writes::Work;
    CHECK(applyStart(h, t, nvs, "B"), "until a retry saves them and frees the places");
}

static void testClaimEndsWithoutNeed() {
    DeductionHoldBack h;
    DeductionTracker t;
    h.holdTotal("K1", 1.0f);
    h.holdTotal("K2", 1.0f);
    h.holdTotal("K3", 1.0f);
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
    FakeNvs nvs;
    h.holdTotal("K1", 1.0f);
    h.holdTotal("K2", 1.0f);
    h.holdTotal("K3", 1.0f);
    h.holdTotal("A", 1.0f);
    CHECK(start(h, t, "A"), "A has a place already");
    CHECK(store(h, nvs, "A", 2.0f) && !h.has("A"), "a good store for A frees its place");
    CHECK(!start(h, t, "B"), "A's freed place is still what A would need");
    CHECK(settleRefused(h, t, nvs, "A") && h.has("A"), "and A gets it when its settlement is refused");
}

// The review of bc6935f: four uids applied, NVS refused all four settlements,
// and each now reads as nothing pending, so none of them reaches a save of its
// own. Recovery has to come from the retry at the start of any apply.
static void testRecoveryWithoutRescans() {
    DeductionHoldBack h;
    DeductionTracker t;
    FakeNvs nvs;
    const char* uids[] = {"A", "B", "C", "D"};
    for (const char* uid : uids) nvs.stored[uid] = 10.0f;
    nvs.stored["D"] = 25.0f;  // more pending than the claim took
    nvs.writes = FakeNvs::Writes::Fail;
    bool held = true;
    for (const char* uid : uids) held = held && applyStart(h, t, nvs, uid) && settleRefused(h, t, nvs, uid);
    CHECK(held, "four refused settlements fill the table");
    CHECK(!applyStart(h, t, nvs, "E"), "another uid is refused while NVS fails");
    CHECK(near(nvs.at("A"), 10.0f) && near(pending(h, nvs, "A"), 0.0f), "NVS still has the stale total, A reads 0");

    nvs.writes = FakeNvs::Writes::Work;
    CHECK(applyStart(h, t, nvs, "E"), "NVS back: the next apply for any uid frees the places");
    bool freed = true;
    for (const char* uid : uids) freed = freed && !h.has(uid);
    CHECK(freed, "every held-back entry is gone");
    CHECK(nvs.stored.count("A") == 0 && nvs.stored.count("C") == 0, "settled totals are erased");
    CHECK(near(nvs.at("D"), 15.0f), "the rest of a larger total stays stored");
}

// The review of fd0df23: NVS 25 g, 10 g held back. A retry's write lands but
// reports a failure; the next retry must write 15 again, not take 10 off 15.
static void testRetryThatLandsButFails() {
    DeductionHoldBack h;
    FakeNvs nvs;
    nvs.stored["A"] = 25.0f;
    h.holdGrams("A", 10.0f);  // the stored total was unreadable at the settlement
    nvs.writes = FakeNvs::Writes::LandButFail;
    CHECK(persist(h, nvs) == 0 && h.has("A") && near(nvs.at("A"), 15.0f), "the write lands, the hold stays");
    CHECK(near(pending(h, nvs, "A"), 15.0f), "A reads its held total");
    CHECK(persist(h, nvs) == 0 && near(nvs.at("A"), 15.0f), "a second failing retry writes 15 again");
    nvs.writes = FakeNvs::Writes::Work;
    CHECK(persist(h, nvs) == 1 && !h.has("A") && near(nvs.at("A"), 15.0f), "and ends at 15, not 5");
}

static void testSettlementThatLandsButFails() {
    DeductionHoldBack h;
    FakeNvs nvs;
    nvs.stored["A"] = 25.0f;
    nvs.writes = FakeNvs::Writes::LandButFail;
    const DeductionHoldBack::Settled s = settle(h, nvs, "A", 10.0f);
    CHECK(s.outcome == DeductionHoldBack::Settled::Outcome::Held && s.known && near(s.remainder, 15.0f),
          "the settlement lands, reports a failure and holds 15");
    CHECK(near(pending(h, nvs, "A"), 15.0f) && near(h.lenientTotal("A", nvs.at("A")), 15.0f),
          "A reads 15 both ways, not 5");
    CHECK(persist(h, nvs) == 0 && near(nvs.at("A"), 15.0f), "a retry that lands and fails again stays at 15");
    nvs.writes = FakeNvs::Writes::Work;
    CHECK(persist(h, nvs) == 1 && near(nvs.at("A"), 15.0f), "the good retry ends at 15");

    nvs.stored["B"] = 10.0f;
    nvs.writes = FakeNvs::Writes::LandButFail;
    settle(h, nvs, "B", 10.0f);
    CHECK(h.has("B") && nvs.stored.count("B") == 0 && near(pending(h, nvs, "B"), 0.0f),
          "an erase that lands and fails holds 0");
    nvs.stored["B"] = 10.0f;  // NVS still shows it: the hold must not trust it
    CHECK(near(pending(h, nvs, "B"), 0.0f), "B still reads 0 while held");
    nvs.writes = FakeNvs::Writes::Work;
    CHECK(persist(h, nvs) == 1 && nvs.stored.count("B") == 0, "the retry erases it");
}

static void testSettlementUnreadable() {
    DeductionHoldBack h;
    FakeNvs nvs;
    nvs.stored["A"] = 25.0f;
    nvs.readsFail = true;
    const int writes = nvs.writeCount;
    const DeductionHoldBack::Settled s = settle(h, nvs, "A", 10.0f);
    CHECK(!s.known && s.outcome == DeductionHoldBack::Settled::Outcome::Held && nvs.writeCount == writes,
          "an unreadable total is not written over, the grams are held");
    CHECK(persist(h, nvs) == 0 && near(nvs.at("A"), 25.0f), "no retry writes before a good read");
    nvs.readsFail = false;
    nvs.writes = FakeNvs::Writes::LandButFail;
    CHECK(persist(h, nvs) == 0 && near(nvs.at("A"), 15.0f), "the first good read fixes the total at 15");
    nvs.readsFail = true;  // the fixed total needs no read any more
    nvs.writes = FakeNvs::Writes::Work;
    CHECK(persist(h, nvs) == 1 && near(nvs.at("A"), 15.0f), "and the retry writes 15 again, not 5");
}

// A booking stored for a held key adds to the held total. When its write
// lands but fails, the hold keeps the old total, so the caller's retry adds
// the grams once.
static void testStoreWhileHeld() {
    DeductionHoldBack h;
    FakeNvs nvs;
    nvs.stored["A"] = 25.0f;
    nvs.writes = FakeNvs::Writes::Fail;
    settle(h, nvs, "A", 10.0f);
    CHECK(h.has("A") && near(pending(h, nvs, "A"), 15.0f), "A held at 15");

    nvs.writes = FakeNvs::Writes::LandButFail;
    CHECK(!store(h, nvs, "A", 5.0f) && near(nvs.at("A"), 20.0f), "a store lands at 20 and reports a failure");
    CHECK(near(pending(h, nvs, "A"), 15.0f), "the hold stays at 15: the 5 g were reported not stored");
    CHECK(!store(h, nvs, "A", 5.0f) && near(nvs.at("A"), 20.0f), "the caller's retry lands at 20 again, not 25");
    nvs.writes = FakeNvs::Writes::Work;
    CHECK(store(h, nvs, "A", 5.0f) && !h.has("A") && near(nvs.at("A"), 20.0f), "the good retry stores 20 and frees A");

    nvs.stored["B"] = 25.0f;
    nvs.writes = FakeNvs::Writes::Fail;
    settle(h, nvs, "B", 10.0f);
    nvs.writes = FakeNvs::Writes::LandButFail;
    store(h, nvs, "B", 5.0f);
    nvs.writes = FakeNvs::Writes::Work;
    CHECK(persist(h, nvs) == 1 && near(nvs.at("B"), 15.0f), "a retry between writes the held 15");
    CHECK(store(h, nvs, "B", 5.0f) && near(nvs.at("B"), 20.0f), "and the caller's retry then adds 5 once");

    nvs.stored["C"] = 25.0f;
    nvs.writes = FakeNvs::Writes::Fail;
    settle(h, nvs, "C", 10.0f);
    CHECK(!store(h, nvs, "C", 5.0f) && near(nvs.at("C"), 25.0f) && near(pending(h, nvs, "C"), 15.0f),
          "a store that does not land leaves NVS and the hold as they were");
}

int main() {
    printf("=== Deduction hold-back tests ===\n");
    testTable();
    testLastPlaceIsReserved();
    testClaimEndsWithoutNeed();
    testFreedKeyHandsBackItsPlace();
    testRecoveryWithoutRescans();
    testRetryThatLandsButFails();
    testSettlementThatLandsButFails();
    testSettlementUnreadable();
    testStoreWhileHeld();
    printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
