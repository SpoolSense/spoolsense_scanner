// Spool share tests — #389. A tray whose spool changed during a print books
// each part of its grams on the spool that supplied it.
#include "BambuSpoolShares.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

static bool near(double a, double b) { return std::fabs(a - b) <= 1e-4; }

static const BambuSlot T1 = BambuTray::fromMapping2(0, 0);
static const BambuSlot T2 = BambuTray::fromMapping2(0, 1);
static const BambuSlot SLOTS[] = {T1, T2};

// Filament 0 feeds T1 with 1 g a layer, filament 1 feeds T2 with 10 g a layer.
static const BambuUsageRow ROWS[] = {
    {0, 0, 1.0f}, {0, 1, 10.0f}, {1, 0, 1.0f}, {1, 1, 10.0f}, {2, 0, 1.0f},
    {3, 0, 1.0f}, {3, 1, 10.0f}, {4, 0, 1.0f},
};
static const size_t ROW_COUNT = sizeof(ROWS) / sizeof(ROWS[0]);

struct Share {
    std::string uid;
    float grams;
};

static std::vector<Share> split(const BambuSpoolShares& shares, const BambuUsageTracker& tracker, const BambuSlot& slot,
                                const BambuSpool& last) {
    std::vector<Share> out;
    const float total = tracker.gramsFor(slot);
    shares.split(tracker, slot, total, last, [&](const BambuSpool& spool, float grams) {
        out.push_back({spool.uid, grams});
    });
    return out;
}

static BambuTrayLinks linked(const BambuSlot& slot, const char* uid, uint32_t nowMs = 0) {
    BambuTrayLinks t;
    t.onScan(uid, 1, nowMs);
    t.onTrayFilled(slot, nowMs);
    return t;
}

static BambuUsageTracker finished() {
    BambuUsageTracker tracker;
    tracker.begin(ROWS, ROW_COUNT, SLOTS, 2);
    tracker.onFinished();
    return tracker;
}

static void testGramsBefore() {
    const BambuUsageTracker tracker = finished();
    CHECK(near(tracker.gramsBefore(T1, 0), 0) && near(tracker.gramsBefore(T1, 1), 0),
          "nothing is used before layer 2 starts");
    CHECK(near(tracker.gramsBefore(T1, 2), 1) && near(tracker.gramsBefore(T2, 2), 10),
          "layer 2 starting means table layer 0 is used");
    CHECK(near(tracker.gramsBefore(T1, 4), 3) && near(tracker.gramsBefore(T2, 4), 20), "the cut is per tray");
    CHECK(near(tracker.gramsBefore(T1, BambuSpoolShares::AFTER_END), 5) &&
              near(tracker.gramsBefore(T2, BambuSpoolShares::AFTER_END), 30),
          "after the end the whole table counts");
    CHECK(near(tracker.gramsBefore(BambuTray::fromMapping2(0, 2), 9), 0), "a tray the print did not use has none");

    BambuUsageTracker half;
    half.begin(ROWS, ROW_COUNT, SLOTS, 2);
    half.onLayer(3);
    CHECK(near(half.gramsBefore(T1, 5), 4), "it reads the table, not only what was booked so far");
}

static void testUnchangedTray() {
    const BambuUsageTracker tracker = finished();
    BambuSpoolShares shares;
    const BambuTrayLinks links = linked(T1, "0A");
    const std::vector<Share> got = split(shares, tracker, T1, links.spoolFor(T1));
    CHECK(got.size() == 1 && got[0].uid == "0A" && near(got[0].grams, 5), "an unchanged tray is one share for its spool");

    BambuTrayLinks other = linked(T2, "0B");
    BambuTrayLinks before = other;
    other.onTrayEmptied(T2, 10);
    CHECK(shares.noteChanges(before, other, 3) && shares.count() == 1, "a change on another tray is noted");
    const std::vector<Share> again = split(shares, tracker, T1, links.spoolFor(T1));
    CHECK(again.size() == 1 && again[0].uid == "0A" && near(again[0].grams, 5), "and leaves this tray alone");
}

static void testSwapDuringPrint() {
    const BambuUsageTracker tracker = finished();
    BambuSpoolShares shares;
    BambuTrayLinks links = linked(T1, "0A");

    BambuTrayLinks before = links;
    links.onTrayEmptied(T1, 100);
    CHECK(shares.noteChanges(before, links, 3) && shares.count() == 1, "the spool going out is noted");
    before = links;
    links.onScan("0B", 2, 110);
    links.onTrayFilled(T1, 120);
    CHECK(shares.noteChanges(before, links, 3) && shares.count() == 2, "a new spool going in is noted too");

    const std::vector<Share> got = split(shares, tracker, T1, links.spoolFor(T1));
    CHECK(got.size() == 2 && got[0].uid == "0A" && near(got[0].grams, 2) && got[1].uid == "0B" && near(got[1].grams, 3),
          "the old spool gets what was used before layer 3, the new one the rest");
}

static void testLinkedMidPrint() {
    const BambuUsageTracker tracker = finished();
    BambuSpoolShares shares;
    BambuTrayLinks links;
    const BambuTrayLinks before = links;
    links.onScan("0B", 2, 0);
    links.onTrayFilled(T2, 0);
    CHECK(shares.noteChanges(before, links, 4), "a tray linked during the print is noted");
    const std::vector<Share> got = split(shares, tracker, T2, links.spoolFor(T2));
    CHECK(got.size() == 2 && got[0].uid.empty() && near(got[0].grams, 20) && got[1].uid == "0B" && near(got[1].grams, 10),
          "its earlier grams belong to no spool, only the rest to the new one");
}

static void testReturnedSpool() {
    const BambuUsageTracker tracker = finished();
    BambuSpoolShares shares;
    BambuTrayLinks links = linked(T1, "0A");
    BambuTrayLinks before = links;
    links.onTrayEmptied(T1, 100);
    shares.noteChanges(before, links, 3);
    before = links;
    CHECK(links.onTrayFilled(T1, 200).outcome == BambuFillOutcome::Returned, "the spool comes back");
    shares.noteChanges(before, links, 3);
    const std::vector<Share> got = split(shares, tracker, T1, links.spoolFor(T1));
    float forA = 0.0f;
    for (const Share& s : got) {
        if (s.uid == "0A") forA += s.grams;
    }
    CHECK(near(forA, 5), "a spool that went out and came back gets all of the tray's grams");
}

static void testAfterEnd() {
    const BambuUsageTracker tracker = finished();
    BambuSpoolShares shares;
    BambuTrayLinks links = linked(T1, "0A");
    BambuTrayLinks before = links;
    links.onTrayEmptied(T1, 100);
    links.onScan("0B", 2, 110);
    links.onTrayFilled(T1, 120);
    shares.noteChanges(before, links, BambuSpoolShares::AFTER_END);
    const std::vector<Share> got = split(shares, tracker, T1, links.spoolFor(T1));
    CHECK(got.size() == 1 && got[0].uid == "0A" && near(got[0].grams, 5),
          "a swap after the print ended leaves every gram on the spool that printed it");
}

static void testStoppedPrint() {
    BambuUsageTracker tracker;
    tracker.begin(ROWS, ROW_COUNT, SLOTS, 2);
    tracker.onStopped(2);
    BambuSpoolShares shares;
    BambuTrayLinks links = linked(T1, "0A");
    BambuTrayLinks before = links;
    links.onTrayEmptied(T1, 100);
    links.onScan("0B", 2, 110);
    links.onTrayFilled(T1, 120);
    shares.noteChanges(before, links, 4);
    const std::vector<Share> got = split(shares, tracker, T1, links.spoolFor(T1));
    CHECK(got.size() == 1 && got[0].uid == "0A" && near(got[0].grams, 2),
          "a cut past the stop gives no more than the tray used");
}

static void testFull() {
    BambuSpoolShares shares;
    BambuTrayLinks a = linked(T1, "0A");
    BambuTrayLinks none;
    bool ok = true;
    for (size_t i = 0; i < BambuSpoolShares::MAX_CHANGES; i++) ok = shares.noteChanges(a, none, 2) && ok;
    CHECK(ok && shares.count() == BambuSpoolShares::MAX_CHANGES && !shares.dropped(), "it holds MAX_CHANGES changes");
    CHECK(!shares.noteChanges(a, none, 3) && shares.dropped() && shares.count() == BambuSpoolShares::MAX_CHANGES,
          "one more is refused and reported");
    shares.clear();
    CHECK(shares.count() == 0 && !shares.dropped(), "clear starts over");

    const BambuUsageTracker tracker = finished();
    float sum = 0.0f;
    shares.noteChanges(a, none, 3);
    const float left =
        shares.split(tracker, T1, 5.0f, BambuTrayLinks::noSpool(), [&](const BambuSpool&, float grams) { sum += grams; });
    CHECK(near(sum, 5) && near(left, 0), "the shares add up to the tray's total");
}

// The history fills with T1 going out and back at layer 2. Then, at layer 4,
// A is replaced by B, and that change finds no room.
static void testOverflowLeavesRemainderUnbooked() {
    const BambuUsageTracker tracker = finished();
    BambuSpoolShares shares;
    BambuTrayLinks links = linked(T1, "0A");
    for (size_t i = 0; i < BambuSpoolShares::MAX_CHANGES / 2; i++) {
        BambuTrayLinks before = links;
        links.onTrayEmptied(T1, 100);
        shares.noteChanges(before, links, 2);
        before = links;
        links.onTrayFilled(T1, 100);
        shares.noteChanges(before, links, 2);
    }
    CHECK(shares.count() == BambuSpoolShares::MAX_CHANGES && !shares.dropped() && links.spoolFor(T1).known(),
          "sixteen returns fill the history");
    BambuTrayLinks before = links;
    links.onTrayEmptied(T1, 200);
    links.onScan("0B", 2, 210);
    links.onTrayFilled(T1, 220);
    CHECK(!shares.noteChanges(before, links, 4) && shares.uncertain(T1) && !shares.uncertain(T2),
          "the swap finds no room and only that tray is uncertain");

    std::vector<Share> got;
    const float left = shares.split(tracker, T1, tracker.gramsFor(T1), links.spoolFor(T1),
                                    [&](const BambuSpool& spool, float grams) { got.push_back({spool.uid, grams}); });
    float forA = 0.0f;
    float forB = 0.0f;
    for (const Share& g : got) {
        if (g.uid == "0A") forA += g.grams;
        if (g.uid == "0B") forB += g.grams;
    }
    CHECK(near(forA, 1) && near(forB, 0), "the known share stays with A and B gets nothing it may not have used");
    CHECK(near(left, 4) && near(forA + left, 5), "the rest is returned as unbooked, so the total still adds up");

    const BambuTrayLinks other = linked(T2, "0C");
    std::vector<Share> t2;
    const float none = shares.split(tracker, T2, tracker.gramsFor(T2), other.spoolFor(T2),
                                    [&](const BambuSpool& spool, float grams) { t2.push_back({spool.uid, grams}); });
    CHECK(near(none, 0) && t2.size() == 1 && t2[0].uid == "0C" && near(t2[0].grams, 30),
          "a tray without a lost change books as before");

    shares.clear();
    CHECK(!shares.uncertain(T1) && !shares.dropped(), "clear forgets the uncertainty");
}

int main() {
    printf("=== Bambu spool share tests ===\n");
    testGramsBefore();
    testUnchangedTray();
    testSwapDuringPrint();
    testLinkedMidPrint();
    testReturnedSpool();
    testAfterEnd();
    testStoppedPrint();
    testFull();
    testOverflowLeavesRemainderUnbooked();
    printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
