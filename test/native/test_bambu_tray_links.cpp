// Tray link tests — #389. A scan stages a spool; the next tray that gets a
// spool inside the window holds it. Times are millis() and may wrap.
#include "BambuTrayLinks.h"
#include <cstdint>
#include <cstdio>
#include <cstring>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

static const uint32_t WINDOW = BambuTrayLinks::STAGE_WINDOW_MS;
static const int32_t NO_ID = BambuTrayLinks::NO_SPOOLMAN_ID;

static const BambuSlot T1 = BambuTray::fromMapping2(0, 0);
static const BambuSlot T2 = BambuTray::fromMapping2(0, 1);
static const BambuSlot T3 = BambuTray::fromMapping2(33, 6);
static const BambuSlot T4 = BambuTray::fromMapping2(0, 2);
static const BambuSlot EXTERNAL = BambuTray::fromMapping2(255, 0);

static const char* const UID_A = "04A1B2C3D4E5F6";
static const char* const UID_B = "04112233445566";
static const char* const UID_C = "DEADBEEF";
static const char* const UID_LONG = "E004010012345678";

static bool is(const BambuFillResult& r, BambuFillOutcome outcome, bool changed) {
    return r.outcome == outcome && r.changed == changed;
}

static bool sameSpool(const BambuSpool& spool, const char* uid, int32_t id) {
    return spool.known() && strcmp(spool.uid, uid) == 0 && spool.spoolmanId == id;
}

static bool noSpool(const BambuSpool& spool) {
    return !spool.known() && spool.uid[0] == '\0' && spool.spoolmanId == NO_ID;
}

static bool holds(const BambuTrayLinks& t, const BambuSlot& slot, const char* uid, int32_t id) {
    return sameSpool(t.spoolFor(slot), uid, id) && BambuTray::same(t.slotFor(uid), slot);
}

static bool unlinked(const BambuTrayLinks& t, const BambuSlot& slot) { return noSpool(t.spoolFor(slot)); }

static bool linkIs(const BambuTrayLinks& t, size_t i, const BambuSlot& slot, const char* uid, int32_t id) {
    const BambuTrayLink entry = t.link(i);
    return BambuTray::same(entry.slot, slot) && sameSpool(entry.spool, uid, id);
}

static bool put(BambuTrayLinks& t, const BambuSlot& slot, const char* uid, int32_t id, uint32_t nowMs = 0) {
    return t.onScan(uid, id, nowMs) && is(t.onTrayFilled(slot, nowMs), BambuFillOutcome::Linked, true);
}

// As after a restart: the links come back from their stored form.
static void reload(BambuTrayLinks& t) {
    uint8_t blob[BambuTrayLinks::MAX_BLOB_SIZE];
    BambuTrayLinks back;
    if (back.load(blob, t.save(blob, sizeof(blob)))) t = back;
}

static void testScanThenFill() {
    BambuTrayLinks t;
    CHECK(t.count() == 0 && !t.staged(0) && noSpool(t.stagedSpool(0)) && unlinked(t, T1) &&
          !t.slotFor(UID_A).valid && !t.link(0).slot.valid && noSpool(t.link(0).spool),
          "a new table has no links and nothing staged");

    CHECK(t.onScan(UID_A, 12, 1000), "a scan is staged");
    CHECK(t.staged(1000) && sameSpool(t.stagedSpool(1000), UID_A, 12), "the staged spool can be read back");
    CHECK(t.count() == 0 && !t.slotFor(UID_A).valid, "a scan alone links nothing");

    CHECK(is(t.onTrayFilled(T1, 2000), BambuFillOutcome::Linked, true), "the next tray filled gets the staged spool");
    CHECK(holds(t, T1, UID_A, 12) && t.count() == 1 && linkIs(t, 0, T1, UID_A, 12), "the link reads back by tray, by uid and by index");
    CHECK(!t.staged(2000) && noSpool(t.stagedSpool(2000)), "linking uses up the staging");

    CHECK(is(t.onTrayFilled(T2, 3000), BambuFillOutcome::UnknownSpool, false),
          "a second tray filled after one scan gets nothing");
    CHECK(unlinked(t, T2) && holds(t, T1, UID_A, 12) && t.count() == 1, "only the first tray holds the spool");
    CHECK(!t.link(1).slot.valid && noSpool(t.link(1).spool), "an index past the last link gives no link");
}

static void testNewerScanWins() {
    BambuTrayLinks t;
    t.onScan(UID_A, 1, 1000);
    CHECK(t.onScan(UID_B, 2, 1500) && sameSpool(t.stagedSpool(1500), UID_B, 2), "a newer scan replaces the staged one");
    CHECK(is(t.onTrayFilled(T1, 2000), BambuFillOutcome::Linked, true) && holds(t, T1, UID_B, 2) &&
          !t.slotFor(UID_A).valid && t.count() == 1,
          "scan A, scan B, fill: the tray holds B and A is nowhere");

    BambuTrayLinks late;
    late.onScan(UID_A, 1, 1000);
    late.onScan(UID_B, 2, 1000 + WINDOW - 1);
    CHECK(late.staged(1000 + WINDOW + 5) && is(late.onTrayFilled(T1, 1000 + WINDOW + 5), BambuFillOutcome::Linked, true),
          "the window runs from the newer scan");
}

static void testScanInput() {
    BambuTrayLinks t;
    CHECK(!t.onScan(nullptr, 1, 0) && !t.onScan("", 1, 0) && !t.staged(0), "a missing or empty uid is ignored");
    CHECK(!t.onScan("E0040100123456789", 1, 0) && !t.staged(0), "a uid of 17 characters is ignored");
    CHECK(!t.onScan("E00401001234567G", 1, 0) && !t.staged(0), "16 characters with a bad last one are ignored");
    CHECK(!t.onScan("04a1b2c3", 1, 0) && !t.onScan("04G1B2C3", 1, 0) && !t.onScan("04 1B2C3", 1, 0) &&
          !t.onScan("04A1B2C/", 1, 0) && !t.onScan("04A1B2C:", 1, 0) && !t.onScan("04A1B2C@", 1, 0) && !t.staged(0),
          "lower case and anything that is not a hex digit are ignored");

    CHECK(t.onScan("0", 1, 0) && sameSpool(t.stagedSpool(0), "0", 1), "one character is a uid");
    CHECK(t.onScan("09AF", 1, 0) && sameSpool(t.stagedSpool(0), "09AF", 1), "the ends of both digit ranges are hex");
    CHECK(t.onScan(UID_LONG, 7, 0) && sameSpool(t.stagedSpool(0), UID_LONG, 7), "16 characters are a uid");

    CHECK(!t.onScan("", 9, 50) && !t.onScan("XYZ", 9, 50) && sameSpool(t.stagedSpool(50), UID_LONG, 7),
          "an ignored scan leaves the staged one alone");

    CHECK(t.onScan(UID_C, 5, 0) && sameSpool(t.stagedSpool(0), UID_C, 5),
          "a short uid after a long one keeps nothing of the long one");
    CHECK(t.onScan(UID_A, 0, 0) && sameSpool(t.stagedSpool(0), UID_A, NO_ID), "Spoolman id 0 is stored as unknown");
    CHECK(t.onScan(UID_A, -7, 0) && sameSpool(t.stagedSpool(0), UID_A, NO_ID), "a negative Spoolman id is stored as unknown");
    CHECK(t.onScan(UID_A, 1, 0) && sameSpool(t.stagedSpool(0), UID_A, 1), "Spoolman id 1 is kept");
    CHECK(t.onScan(UID_A, INT32_MAX, 0) && sameSpool(t.stagedSpool(0), UID_A, INT32_MAX), "the largest Spoolman id is kept");
}

static void testExpiry() {
    const uint32_t t0 = 1000;
    BambuTrayLinks t;
    t.onScan(UID_A, 1, t0);
    CHECK(t.staged(t0 + WINDOW - 1) && sameSpool(t.stagedSpool(t0 + WINDOW - 1), UID_A, 1), "still staged one ms before the window ends");
    CHECK(!t.staged(t0 + WINDOW) && noSpool(t.stagedSpool(t0 + WINDOW)), "not staged exactly at the window");
    CHECK(WINDOW == 300000u, "the window is five minutes");

    CHECK(is(t.onTrayFilled(T1, t0 + WINDOW - 1), BambuFillOutcome::Linked, true) && holds(t, T1, UID_A, 1),
          "a fill one ms before the window ends links");

    BambuTrayLinks late;
    late.onScan(UID_A, 1, t0);
    CHECK(is(late.onTrayFilled(T1, t0 + WINDOW), BambuFillOutcome::UnknownSpool, false) && unlinked(late, T1) && late.count() == 0,
          "a fill exactly at the window links nothing");
    CHECK(!late.staged(t0 + 1), "a staging that ran out at a fill is gone for good");

    BambuTrayLinks tick;
    CHECK(!tick.expireStaging(5), "with nothing staged there is nothing to expire");
    tick.onScan(UID_A, 1, t0);
    CHECK(!tick.expireStaging(t0 + WINDOW - 1) && tick.staged(t0 + WINDOW - 1), "expireStaging keeps a staging inside the window");
    CHECK(tick.expireStaging(t0 + WINDOW), "expireStaging reports the staging it drops");
    CHECK(!tick.staged(t0 + 1) && !tick.expireStaging(t0 + WINDOW), "a dropped staging does not come back when the clock wraps round");
}

static void testClockWrap() {
    BambuTrayLinks t;
    t.onScan(UID_A, 1, UINT32_MAX - 255);
    CHECK(t.staged(UINT32_MAX) && t.staged(0) && t.staged(100), "a staging lives on across the wrap of millis()");
    CHECK(is(t.onTrayFilled(T1, 100), BambuFillOutcome::Linked, true) && holds(t, T1, UID_A, 1),
          "a fill after the wrap links a scan from before it");

    BambuTrayLinks edge;
    const uint32_t t0 = UINT32_MAX - 999;
    edge.onScan(UID_B, 2, t0);
    CHECK(edge.staged(t0 + WINDOW - 1) && t0 + WINDOW - 1 < t0, "across the wrap, still staged one ms before the window ends");
    CHECK(!edge.staged(t0 + WINDOW), "across the wrap, not staged exactly at the window");
    CHECK(!edge.expireStaging(t0 + WINDOW - 1) && edge.expireStaging(t0 + WINDOW), "across the wrap, expireStaging uses the same limit");
}

static void testMove() {
    BambuTrayLinks t;
    put(t, T1, UID_A, 5);
    t.onScan(UID_A, 5, 100);
    CHECK(is(t.onTrayFilled(T2, 200), BambuFillOutcome::Linked, true) && holds(t, T2, UID_A, 5) &&
          unlinked(t, T1) && t.count() == 1,
          "a linked spool scanned and put in another tray moves there");

    put(t, T1, UID_B, 6);
    t.onScan(UID_A, 5, 300);
    CHECK(is(t.onTrayFilled(T1, 400), BambuFillOutcome::Linked, true) && holds(t, T1, UID_A, 5) &&
          unlinked(t, T2) && !t.slotFor(UID_B).valid && t.count() == 1,
          "moving onto a linked tray replaces that tray's spool and frees the old tray");

    BambuTrayLinks order;
    put(order, T1, UID_A, 1);
    put(order, T2, UID_B, 2);
    put(order, T3, UID_C, 3);
    order.onScan(UID_A, 1, 0);
    CHECK(is(order.onTrayFilled(T3, 0), BambuFillOutcome::Linked, true) && order.count() == 2 &&
          linkIs(order, 0, T2, UID_B, 2) && linkIs(order, 1, T3, UID_A, 1) &&
          unlinked(order, T1) && !order.slotFor(UID_C).valid,
          "a move onto a later link leaves the links in between untouched");

    BambuTrayLinks swap;
    put(swap, T1, UID_A, 1);
    swap.onScan(UID_B, 2, 0);
    CHECK(is(swap.onTrayFilled(T1, 0), BambuFillOutcome::Linked, true) && holds(swap, T1, UID_B, 2) &&
          !swap.slotFor(UID_A).valid && swap.count() == 1,
          "a scanned spool put in a linked tray takes the tray over");
}

static void testSameTrayAgain() {
    BambuTrayLinks t;
    put(t, T1, UID_A, 5);
    put(t, T2, UID_B, 6);

    t.onScan(UID_A, 5, 0);
    CHECK(is(t.onTrayFilled(T1, 0), BambuFillOutcome::Linked, false) && linkIs(t, 0, T1, UID_A, 5) &&
          linkIs(t, 1, T2, UID_B, 6) && t.count() == 2,
          "the same spool in the same tray, first link: linked, nothing changed, order kept");
    t.onScan(UID_A, NO_ID, 0);
    CHECK(is(t.onTrayFilled(T1, 0), BambuFillOutcome::Linked, false) && linkIs(t, 0, T1, UID_A, 5),
          "a scan without a Spoolman id keeps the id of the first link");

    t.onScan(UID_B, 6, 0);
    CHECK(is(t.onTrayFilled(T2, 0), BambuFillOutcome::Linked, false) && holds(t, T2, UID_B, 6) && t.count() == 2,
          "the same spool in the same tray is linked but nothing changed");
    CHECK(!t.staged(0), "and the staging is used up");

    t.onScan(UID_B, NO_ID, 0);
    CHECK(is(t.onTrayFilled(T2, 0), BambuFillOutcome::Linked, false) && holds(t, T2, UID_B, 6),
          "a scan without a Spoolman id keeps the id the link has");

    t.onScan(UID_B, 9, 0);
    CHECK(is(t.onTrayFilled(T2, 0), BambuFillOutcome::Linked, true) && holds(t, T2, UID_B, 9) &&
          holds(t, T1, UID_A, 5) && t.count() == 2,
          "a new Spoolman id for the same spool and tray is a change");

    t.onScan(UID_B, NO_ID, 0);
    CHECK(is(t.onTrayFilled(T3, 0), BambuFillOutcome::Linked, true) && holds(t, T3, UID_B, 9) && unlinked(t, T2),
          "a move without a Spoolman id carries the known id along");

    t.onScan(UID_B, 4, 0);
    CHECK(is(t.onTrayFilled(T2, 0), BambuFillOutcome::Linked, true) && holds(t, T2, UID_B, 4),
          "a move with a Spoolman id takes the new id");
}

static void testSimilarUids() {
    const char* const shortUid = "04A1B2C3";
    const char* const longUid = "04A1B2C3D4E5F6";
    const char* const lastDiffers = "04A1B2C3D4E5F7";

    BambuTrayLinks t;
    put(t, T1, longUid, 1);
    CHECK(!t.slotFor(shortUid).valid && !t.slotFor(lastDiffers).valid, "a uid that only starts like a linked one is in no tray");

    CHECK(put(t, T2, shortUid, 2) && put(t, T3, lastDiffers, 3) && t.count() == 3 &&
          holds(t, T1, longUid, 1) && holds(t, T2, shortUid, 2) && holds(t, T3, lastDiffers, 3),
          "uids that share their first characters are different spools");

    uint8_t blob[BambuTrayLinks::MAX_BLOB_SIZE];
    BambuTrayLinks back;
    CHECK(back.load(blob, t.save(blob, sizeof(blob))) && back.count() == 3 && holds(back, T3, lastDiffers, 3),
          "and load as different spools");
}

static void testRescanLeftInPlace() {
    BambuTrayLinks t;
    put(t, T1, UID_A, 5);
    CHECK(t.onScan(UID_A, 5, 1000) && holds(t, T1, UID_A, 5) && t.count() == 1, "scanning a linked spool leaves its link");
    CHECK(t.expireStaging(1000 + WINDOW) && holds(t, T1, UID_A, 5) && t.count() == 1,
          "the staging running out leaves the link of a spool that was not moved");

    t.onScan(UID_A, 5, 2000);
    CHECK(is(t.onTrayFilled(T2, 2000 + WINDOW), BambuFillOutcome::UnknownSpool, false) && holds(t, T1, UID_A, 5) && unlinked(t, T2),
          "a fill after the window does not move the spool");
}

static void testUnknownFill() {
    BambuTrayLinks t;
    put(t, T1, UID_A, 1);
    put(t, T2, UID_B, 2);
    CHECK(is(t.onTrayFilled(T2, 0), BambuFillOutcome::UnknownSpool, true) && unlinked(t, T2) &&
          !t.slotFor(UID_B).valid && t.count() == 1,
          "a fill with nothing staged removes the tray's old link");
    CHECK(holds(t, T1, UID_A, 1), "and leaves the other trays alone");
    CHECK(is(t.onTrayFilled(T2, 0), BambuFillOutcome::UnknownSpool, false) && t.count() == 1,
          "a fill with nothing staged on an unlinked tray changes nothing");
}

static BambuSlot numberedSlot(size_t i);

static void testReturn() {
    const uint32_t RETURN = BambuTrayLinks::RETURN_WINDOW_MS;
    {
        BambuTrayLinks t;
        put(t, T1, UID_A, 7);
        CHECK(t.onTrayEmptied(T1, 1000) && unlinked(t, T1), "a spool taken out loses its link at once");
        CHECK(t.holds(UID_A, 1000) && t.holds(UID_A, 1000 + RETURN - 1) && !t.holds(UID_A, 1000 + RETURN),
              "it is held while it may come back, and no longer");
        CHECK(is(t.onTrayFilled(T1, 1000 + RETURN - 1), BambuFillOutcome::Returned, true) && holds(t, T1, UID_A, 7),
              "back in the same tray just inside the window, it gets its link back with its Spoolman id");
        CHECK(t.onTrayEmptied(T1, 5000) && is(t.onTrayFilled(T1, 5000 + RETURN), BambuFillOutcome::UnknownSpool, false) &&
                  unlinked(t, T1),
              "back in exactly at the end of the window, it does not");
        CHECK(!t.holds(UID_A, 5000 + RETURN), "a spool whose return was missed is not held");
    }
    {
        BambuTrayLinks t;
        put(t, T1, UID_A, 7);
        t.onTrayEmptied(T1, 0);
        t.onScan(UID_B, 2, 10);
        CHECK(is(t.onTrayFilled(T1, 20), BambuFillOutcome::Linked, true) && holds(t, T1, UID_B, 2),
              "a scan in between wins: the scanned spool gets the tray");
        CHECK(!t.holds(UID_A, 20), "and the spool that went out is no longer held");
    }
    {
        BambuTrayLinks t;
        put(t, T1, UID_A, 7);
        t.onTrayEmptied(T1, 0);
        t.onScan(UID_B, 2, 10);
        CHECK(!t.holds(UID_A, 10), "the scan ends the return at once, while its window is still open");
        CHECK(is(t.onTrayFilled(T1, 10 + BambuTrayLinks::STAGE_WINDOW_MS), BambuFillOutcome::UnknownSpool, false) &&
                  unlinked(t, T1),
              "a scan in between that ran out still ends the return");
    }
    {
        BambuTrayLinks t;
        put(t, T1, UID_A, 7);
        t.onTrayEmptied(T1, 0);
        CHECK(is(t.onTrayFilled(T2, 10), BambuFillOutcome::UnknownSpool, false) && unlinked(t, T2),
              "a spool going into another tray is not taken to be the one that went out");
        CHECK(is(t.onTrayFilled(T1, 20), BambuFillOutcome::Returned, true) && holds(t, T1, UID_A, 7),
              "and the first tray can still get its spool back");
        CHECK(is(t.onTrayFilled(T1, 30), BambuFillOutcome::UnknownSpool, true) && unlinked(t, T1),
              "a return is used once: a second fill with nothing staged clears the tray as before");
    }
    {
        BambuTrayLinks t;
        put(t, T1, UID_A, 7);
        put(t, T2, UID_B, 2);
        t.onTrayEmptied(T1, 0);
        t.onTrayEmptied(T2, 0);
        CHECK(is(t.onTrayFilled(T2, 5), BambuFillOutcome::Returned, true) && holds(t, T2, UID_B, 2) &&
                  is(t.onTrayFilled(T1, 6), BambuFillOutcome::Returned, true) && holds(t, T1, UID_A, 7),
              "two trays out at once each get their own spool back");
    }
    {
        BambuTrayLinks t;
        put(t, T1, UID_A, 7);
        reload(t);
        CHECK(t.reconcile(T1, false) && unlinked(t, T1), "a tray found empty after a restart loses its link");
        CHECK(!t.holds(UID_A, 0) && is(t.onTrayFilled(T1, 1), BambuFillOutcome::UnknownSpool, false),
              "and is not kept aside: nobody knows when the spool went out");
    }
    {
        BambuTrayLinks t;
        put(t, T1, UID_A, 7);
        const uint32_t late = 0xFFFFFF00u;
        t.onTrayEmptied(T1, late);
        CHECK(is(t.onTrayFilled(T1, 0x100u), BambuFillOutcome::Returned, true) && holds(t, T1, UID_A, 7),
              "the window works across a millis() wrap");
    }
    {
        BambuTrayLinks t;
        const BambuSlot slots[5] = {numberedSlot(0), numberedSlot(1), numberedSlot(2), numberedSlot(3), numberedSlot(4)};
        const char* uids[5] = {"0A", "0B", "0C", "0D", "0E"};
        for (int i = 0; i < 5; i++) put(t, slots[i], uids[i], i + 1);
        for (int i = 0; i < 5; i++) t.onTrayEmptied(slots[i], static_cast<uint32_t>(i));
        CHECK(!t.holds("0A", 10) && t.holds("0B", 10) && t.holds("0E", 10),
              "with more trays out than it can hold, the oldest removal is dropped");
        CHECK(is(t.onTrayFilled(slots[0], 11), BambuFillOutcome::UnknownSpool, false) &&
                  is(t.onTrayFilled(slots[4], 12), BambuFillOutcome::Returned, true),
              "so the oldest tray stays unlinked and the newest gets its spool back");
        t.onTrayEmptied(slots[4], 20);
        t.onTrayEmptied(slots[4], 21);
        CHECK(t.holds("0B", 30) && t.holds("0E", 30), "a tray emptied twice keeps one entry, not two");
    }
}

static void testRemovalExpiry() {
    const uint32_t RETURN = BambuTrayLinks::RETURN_WINDOW_MS;
    {
        BambuTrayLinks t;
        CHECK(!t.expireRemovals(5), "with nothing taken out there is nothing to expire");
        put(t, T1, UID_A, 7);
        t.onTrayEmptied(T1, 1000);
        CHECK(!t.expireRemovals(1000 + RETURN - 1) && t.holds(UID_A, 1000 + RETURN - 1),
              "expireRemovals keeps a removal inside the window");
        CHECK(is(t.onTrayFilled(T1, 1000 + RETURN - 1), BambuFillOutcome::Returned, true) && holds(t, T1, UID_A, 7),
              "and that spool still gets its link back");
    }
    {
        BambuTrayLinks t;
        put(t, T1, UID_A, 7);
        t.onTrayEmptied(T1, 1000);
        CHECK(t.expireRemovals(1000 + RETURN), "expireRemovals reports the removal it drops");
        CHECK(!t.expireRemovals(1000 + RETURN + 1), "and drops it once");
        const uint32_t wrapped = 1000u + 1000u;  // 2^32 + 1000 ms after the removal, read as 1000 ms
        CHECK(!t.holds(UID_A, wrapped), "a dropped removal is not held when the clock comes round again");
        CHECK(is(t.onTrayFilled(T1, wrapped), BambuFillOutcome::UnknownSpool, false) && unlinked(t, T1),
              "an unscanned refill after a whole wrap does not bring the old spool back");
    }
    {
        BambuTrayLinks t;
        put(t, T1, UID_A, 7);
        put(t, T2, UID_B, 2);
        t.onTrayEmptied(T1, 0);
        t.onTrayEmptied(T2, RETURN - 1);
        CHECK(t.expireRemovals(RETURN) && !t.holds(UID_A, RETURN) && t.holds(UID_B, RETURN),
              "only the removals past their window are dropped");
        CHECK(is(t.onTrayFilled(T2, RETURN + 1), BambuFillOutcome::Returned, true) && holds(t, T2, UID_B, 2),
              "the other one still comes back");
    }
    {
        BambuTrayLinks t;
        put(t, T1, UID_A, 7);
        const uint32_t late = 0xFFFFFF00u;
        t.onTrayEmptied(T1, late);
        CHECK(!t.expireRemovals(0x100u) && t.holds(UID_A, 0x100u), "across a millis() wrap the window is kept");
        CHECK(t.expireRemovals(late + RETURN), "and ends at the same limit");
    }
}

static void testEmptied() {
    BambuTrayLinks t;
    put(t, T1, UID_A, 1);
    put(t, T2, UID_B, 2);
    put(t, T3, UID_C, 3);
    CHECK(t.onTrayEmptied(T1, 0) && unlinked(t, T1) && !t.slotFor(UID_A).valid, "emptying a tray removes its link");
    CHECK(t.count() == 2 && linkIs(t, 0, T2, UID_B, 2) && linkIs(t, 1, T3, UID_C, 3), "the links after it close the gap");
    CHECK(!t.onTrayEmptied(T1, 0) && t.count() == 2, "emptying an unlinked tray changes nothing");
    CHECK(t.onTrayEmptied(T3, 0) && t.count() == 1 && linkIs(t, 0, T2, UID_B, 2), "emptying the last link leaves the others");

    CHECK(is(t.onTrayFilled(T1, BambuTrayLinks::RETURN_WINDOW_MS), BambuFillOutcome::UnknownSpool, false) &&
              unlinked(t, T1),
          "putting a spool back after the return window does not bring the link back");

    t.onScan(UID_C, 3, 0);
    CHECK(t.onTrayEmptied(T2, 0) && t.staged(0), "emptying a tray leaves the staging");
    CHECK(is(t.onTrayFilled(T2, 0), BambuFillOutcome::Linked, true) && holds(t, T2, UID_C, 3) && t.count() == 1,
          "scan, pull the old spool, insert the new one: linked");
}

static void testReconcile() {
    BambuTrayLinks t;
    put(t, T1, UID_A, 1);
    put(t, T2, UID_B, 2);
    put(t, T3, UID_C, 3);
    CHECK(!t.awaitingCheck() && !t.reconcile(T2, false) && t.count() == 3,
          "links made since the start are not checked: only a report of the tray emptying ends them");
    reload(t);
    CHECK(t.awaitingCheck(), "links from storage wait for their trays");
    CHECK(!t.reconcile(T1, true) && holds(t, T1, UID_A, 1) && t.count() == 3, "a linked tray that holds a spool keeps its link");
    CHECK(!t.reconcile(T1, false) && holds(t, T1, UID_A, 1), "and is checked once: a later word on it is not a restart any more");
    CHECK(t.reconcile(T2, false) && unlinked(t, T2) && !t.slotFor(UID_B).valid && t.count() == 2,
          "a linked tray found empty loses its link");
    CHECK(!t.reconcile(T2, false) && !t.reconcile(T4, true) && t.count() == 2, "an unlinked tray changes nothing either way");
    CHECK(holds(t, T1, UID_A, 1) && holds(t, T3, UID_C, 3) && t.awaitingCheck(),
          "reconciling one tray leaves the others, and T3 still waits for its first report");
    CHECK(t.reconcile(T3, false) && !t.awaitingCheck(), "T3 reported later, empty: its link goes then");

    reload(t);
    t.onScan(UID_B, 2, 0);
    CHECK(is(t.onTrayFilled(T1, 0), BambuFillOutcome::Linked, true) && !t.reconcile(T1, false) && holds(t, T1, UID_B, 2) &&
              !t.awaitingCheck(),
          "a loaded link replaced since the start is not checked against the old word");
}

static void testInvalidSlots() {
    const BambuSlot unset = BambuTray::none();
    const BambuSlot flagOff = {0, 0, false};
    const BambuSlot unknownUnit = {7, 0, true};
    const BambuSlot pastUnit = {0, 4, true};
    const BambuSlot rackPast = {33, 7, true};

    BambuTrayLinks t;
    put(t, T1, UID_A, 1);
    t.onScan(UID_B, 2, 0);
    CHECK(is(t.onTrayFilled(unset, 0), BambuFillOutcome::Ignored, false) &&
          is(t.onTrayFilled(flagOff, 0), BambuFillOutcome::Ignored, false) && holds(t, T1, UID_A, 1) && t.count() == 1,
          "a fill on an invalid slot is ignored, even when its numbers match a link");
    CHECK(is(t.onTrayFilled(unknownUnit, 0), BambuFillOutcome::Ignored, false) &&
          is(t.onTrayFilled(pastUnit, 0), BambuFillOutcome::Ignored, false) &&
          is(t.onTrayFilled(rackPast, 0), BambuFillOutcome::Ignored, false) && t.count() == 1 &&
          unlinked(t, unknownUnit) && unlinked(t, pastUnit),
          "a fill on a tray BambuTray does not know is ignored");
    CHECK(sameSpool(t.stagedSpool(0), UID_B, 2), "an ignored fill leaves the staging");

    CHECK(!t.onTrayEmptied(unset, 0) && !t.onTrayEmptied(flagOff, 0) && !t.reconcile(flagOff, false) && holds(t, T1, UID_A, 1),
          "emptying or reconciling an invalid slot is ignored");
    CHECK(unlinked(t, unset) && unlinked(t, flagOff), "an invalid slot holds no spool");
    CHECK(!t.slotFor(nullptr).valid && !t.slotFor("").valid && !t.slotFor(UID_C).valid && !t.slotFor("04a1b2c3d4e5f6").valid,
          "a missing, empty, unknown or lower-case uid is in no tray");

    CHECK(is(t.onTrayFilled(EXTERNAL, 0), BambuFillOutcome::Linked, true) && holds(t, EXTERNAL, UID_B, 2),
          "an external spool holder is a tray like any other");
}

static BambuSlot numberedSlot(size_t i) {
    return BambuTray::fromMapping2(static_cast<int>(i / 4), static_cast<int>(i % 4));
}

static void numberedUid(size_t i, char* out, size_t size) { snprintf(out, size, "AB%06X", static_cast<unsigned>(i)); }

static void fillTable(BambuTrayLinks& t) {
    for (size_t i = 0; i < BambuTrayLinks::MAX_LINKS; i++) {
        char uid[17];
        numberedUid(i, uid, sizeof(uid));
        put(t, numberedSlot(i), uid, static_cast<int32_t>(100 + i));
    }
}

static bool tableIntact(const BambuTrayLinks& t, size_t except = SIZE_MAX) {
    for (size_t i = 0; i < BambuTrayLinks::MAX_LINKS; i++) {
        if (i == except) continue;
        char uid[17];
        numberedUid(i, uid, sizeof(uid));
        if (!holds(t, numberedSlot(i), uid, static_cast<int32_t>(100 + i))) return false;
    }
    return true;
}

static void testTableFull() {
    const BambuSlot rack0 = BambuTray::fromMapping2(33, 0);
    const BambuSlot rack1 = BambuTray::fromMapping2(33, 1);
    char uid0[17];
    numberedUid(0, uid0, sizeof(uid0));
    char uid5[17];
    numberedUid(5, uid5, sizeof(uid5));

    BambuTrayLinks t;
    fillTable(t);
    CHECK(t.count() == BambuTrayLinks::MAX_LINKS && BambuTrayLinks::MAX_LINKS == 16 && tableIntact(t), "the table takes 16 links");

    t.onScan(UID_A, 1, 0);
    CHECK(is(t.onTrayFilled(rack0, 0), BambuFillOutcome::TableFull, false), "a 17th link is refused and reported");
    CHECK(t.count() == 16 && tableIntact(t) && unlinked(t, rack0) && !t.slotFor(UID_A).valid && !t.link(16).slot.valid,
          "the refused link overwrites nothing");
    CHECK(!t.staged(0) && is(t.onTrayFilled(rack1, 0), BambuFillOutcome::UnknownSpool, false) && t.count() == 16,
          "the refused scan is used up and does not go to the next tray");

    t.onScan(uid0, 100, 0);
    CHECK(is(t.onTrayFilled(rack0, 0), BambuFillOutcome::Linked, true) && holds(t, rack0, uid0, 100) &&
          unlinked(t, numberedSlot(0)) && t.count() == 16 && tableIntact(t, 0),
          "a full table still moves a spool it knows");

    t.onScan(UID_B, 2, 0);
    CHECK(is(t.onTrayFilled(numberedSlot(5), 0), BambuFillOutcome::Linked, true) && holds(t, numberedSlot(5), UID_B, 2) &&
          !t.slotFor(uid5).valid && t.count() == 16,
          "a full table still replaces the spool of a linked tray");

    CHECK(t.onTrayEmptied(numberedSlot(9), 0) && t.count() == 15, "emptying a tray makes room");
    t.onScan(UID_A, 1, 0);
    CHECK(is(t.onTrayFilled(rack1, 0), BambuFillOutcome::Linked, true) && holds(t, rack1, UID_A, 1) && t.count() == 16,
          "and the next link fits again");
}

static void putLink(uint8_t* p, uint8_t ams, uint8_t slot, uint32_t id, const char* uid) {
    memset(p, 0, BambuTrayLinks::BLOB_LINK_SIZE);
    p[0] = ams;
    p[1] = slot;
    p[2] = static_cast<uint8_t>(id);
    p[3] = static_cast<uint8_t>(id >> 8);
    p[4] = static_cast<uint8_t>(id >> 16);
    p[5] = static_cast<uint8_t>(id >> 24);
    memcpy(p + 6, uid, strlen(uid));
}

static bool sameTable(const BambuTrayLinks& a, const BambuTrayLinks& b) {
    if (a.count() != b.count()) return false;
    for (size_t i = 0; i < a.count(); i++) {
        const BambuTrayLink x = a.link(i);
        const BambuTrayLink y = b.link(i);
        if (!BambuTray::same(x.slot, y.slot) || strcmp(x.spool.uid, y.spool.uid) != 0 ||
            x.spool.spoolmanId != y.spool.spoolmanId) {
            return false;
        }
    }
    return true;
}

static void testSave() {
    uint8_t blob[BambuTrayLinks::MAX_BLOB_SIZE + 8];
    BambuTrayLinks empty;
    memset(blob, 0xEE, sizeof(blob));
    CHECK(empty.blobSize() == 2 && empty.save(blob, sizeof(blob)) == 2 && blob[0] == 1 && blob[1] == 0 && blob[2] == 0xEE,
          "an empty table is saved as version and a count of 0");

    BambuTrayLinks t;
    t.onScan(UID_LONG, 1, 0);
    put(t, T2, UID_C, 0x01020304);
    put(t, T3, UID_LONG, NO_ID);
    put(t, EXTERNAL, UID_A, INT32_MAX);
    t.onScan(UID_B, 9, 0);

    uint8_t expected[2 + 3 * 23];
    expected[0] = 1;
    expected[1] = 3;
    putLink(expected + 2, 0, 1, 0x01020304u, UID_C);
    putLink(expected + 25, 33, 6, 0xFFFFFFFFu, UID_LONG);
    putLink(expected + 48, 255, 0, 0x7FFFFFFFu, UID_A);
    const uint8_t firstLink[23] = {0, 1, 0x04, 0x03, 0x02, 0x01, 'D', 'E', 'A', 'D', 'B', 'E', 'E', 'F',
                                   0, 0, 0, 0, 0, 0, 0, 0, 0};

    memset(blob, 0xEE, sizeof(blob));
    const size_t size = t.save(blob, sizeof(blob));
    CHECK(size == sizeof(expected) && t.blobSize() == size, "three links are saved in 2 + 3 * 23 bytes");
    CHECK(memcmp(blob, expected, sizeof(expected)) == 0 && memcmp(blob + 2, firstLink, sizeof(firstLink)) == 0,
          "the blob is version, count, then tray, id low byte first and the padded uid per link");
    CHECK(blob[size] == 0xEE, "save writes nothing past the blob");

    memset(blob, 0xEE, sizeof(blob));
    CHECK(t.save(blob, size) == size && memcmp(blob, expected, size) == 0 && blob[size] == 0xEE, "a buffer of the exact size is enough");
    memset(blob, 0xEE, sizeof(blob));
    CHECK(t.save(blob, size - 1) == 0 && blob[0] == 0xEE, "a buffer one byte short gives 0 and is not written");
    CHECK(t.save(blob, 0) == 0 && t.save(nullptr, sizeof(blob)) == 0, "no buffer gives 0");

    BambuTrayLinks full;
    fillTable(full);
    CHECK(full.blobSize() == 370 && full.save(blob, sizeof(blob)) == 370 && BambuTrayLinks::MAX_BLOB_SIZE == 370 &&
          BambuTrayLinks::MAX_BLOB_SIZE < 512,
          "a full table is 370 bytes");
    CHECK(full.save(blob, 369) == 0, "a full table does not fit in 369 bytes");
}

static void testSaveThenLoad() {
    uint8_t blob[BambuTrayLinks::MAX_BLOB_SIZE];
    BambuTrayLinks t;
    put(t, T2, UID_C, 0x01020304);
    put(t, T3, UID_LONG, NO_ID);
    put(t, EXTERNAL, UID_A, INT32_MAX);
    put(t, T1, "0", 1);
    t.onScan(UID_B, 9, 0);
    const size_t size = t.save(blob, sizeof(blob));

    BambuTrayLinks back;
    put(back, T1, UID_B, 77);
    CHECK(back.load(blob, size), "a saved table loads");
    CHECK(back.count() == 4 && sameTable(t, back), "save then load gives the same links in the same order");
    CHECK(holds(back, T2, UID_C, 0x01020304) && holds(back, T3, UID_LONG, NO_ID) &&
          holds(back, EXTERNAL, UID_A, INT32_MAX) && holds(back, T1, "0", 1),
          "ids, unknown ids and uids of every length come back");
    CHECK(!back.slotFor(UID_B).valid, "loading replaces what the table held");
    CHECK(!back.staged(0), "the staged scan is not stored");

    uint8_t again[BambuTrayLinks::MAX_BLOB_SIZE];
    CHECK(back.save(again, sizeof(again)) == size && memcmp(again, blob, size) == 0, "a loaded table saves to the same bytes");

    back.onScan(UID_B, 9, 0);
    CHECK(back.load(blob, size) && sameSpool(back.stagedSpool(0), UID_B, 9), "loading leaves a staged scan alone");
    CHECK(is(back.onTrayFilled(T1, 0), BambuFillOutcome::Linked, true) && holds(back, T1, UID_B, 9) &&
          !back.slotFor("0").valid && back.count() == 4,
          "a loaded table takes new links");

    BambuTrayLinks full;
    fillTable(full);
    BambuTrayLinks fullBack;
    CHECK(full.save(blob, sizeof(blob)) == 370 && fullBack.load(blob, 370) && fullBack.count() == 16 &&
          sameTable(full, fullBack) && tableIntact(fullBack),
          "a full table survives save and load");

    BambuTrayLinks none;
    CHECK(none.save(blob, sizeof(blob)) == 2 && fullBack.load(blob, 2) && fullBack.count() == 0 &&
          unlinked(fullBack, numberedSlot(0)),
          "an empty blob loads as an empty table");
}

static const size_t TWO_LINKS = 2 + 2 * 23;

static void twoLinks(uint8_t* blob) {
    blob[0] = 1;
    blob[1] = 2;
    putLink(blob + 2, 0, 0, 5, UID_A);
    putLink(blob + 25, 33, 6, 0xFFFFFFFFu, UID_LONG);
}

// The table holds links before the load, so a refusal that left them, or left
// the links read so far, shows.
static bool refused(const uint8_t* blob, size_t size) {
    BambuTrayLinks t;
    put(t, T2, UID_B, 2);
    put(t, EXTERNAL, UID_C, 3);
    const bool loaded = t.load(blob, size);
    return !loaded && t.count() == 0 && unlinked(t, T1) && unlinked(t, T2) && unlinked(t, EXTERNAL) &&
           !t.slotFor(UID_A).valid && !t.slotFor(UID_B).valid && !t.link(0).slot.valid && t.blobSize() == 2;
}

static void testLoadRefusesBadShape() {
    uint8_t blob[2 + 17 * 23];
    BambuTrayLinks ok;
    twoLinks(blob);
    CHECK(ok.load(blob, TWO_LINKS) && holds(ok, T1, UID_A, 5) && holds(ok, T3, UID_LONG, NO_ID) && ok.count() == 2,
          "the blob the refusals start from loads");

    CHECK(refused(nullptr, TWO_LINKS) && refused(blob, 0), "no blob, or an empty one, is refused");
    // One byte long for real, so a read past it shows under a sanitizer.
    const uint8_t versionOnly[1] = {1};
    CHECK(refused(versionOnly, 1), "a blob that ends after the version byte is refused");

    twoLinks(blob); blob[0] = 0;
    CHECK(refused(blob, TWO_LINKS), "version 0 is refused");
    twoLinks(blob); blob[0] = 2;
    CHECK(refused(blob, TWO_LINKS), "a newer version is refused");

    twoLinks(blob);
    CHECK(refused(blob, TWO_LINKS - 1), "a blob one byte short is refused");
    CHECK(refused(blob, TWO_LINKS + 1), "a blob one byte long is refused");
    twoLinks(blob); blob[1] = 1;
    CHECK(refused(blob, TWO_LINKS), "more bytes than the count says are refused");
    twoLinks(blob); blob[1] = 3;
    CHECK(refused(blob, TWO_LINKS), "fewer bytes than the count says are refused");
    twoLinks(blob); blob[1] = 0;
    CHECK(refused(blob, TWO_LINKS), "a count of 0 with links behind it is refused");

    blob[0] = 1;
    blob[1] = 17;
    for (size_t i = 0; i < 17; i++) {
        char uid[17];
        numberedUid(i, uid, sizeof(uid));
        const BambuSlot slot = i < 16 ? numberedSlot(i) : BambuTray::fromMapping2(33, 0);
        putLink(blob + 2 + i * 23, slot.ams, slot.slot, 1, uid);
    }
    CHECK(refused(blob, sizeof(blob)), "17 links are refused even when every one is good");
    blob[1] = 16;
    CHECK(ok.load(blob, 2 + 16 * 23) && ok.count() == 16, "the same 16 links load");
}

static void testLoadRefusesBadLinks() {
    uint8_t blob[TWO_LINKS];
    BambuTrayLinks ok;

    twoLinks(blob); blob[2] = 7;
    CHECK(refused(blob, TWO_LINKS), "an AMS unit BambuTray does not know is refused");
    twoLinks(blob); blob[3] = 4;
    CHECK(refused(blob, TWO_LINKS), "a slot past the end of its unit is refused");
    twoLinks(blob); blob[25] = 255; blob[26] = 255;
    CHECK(refused(blob, TWO_LINKS), "the unused-filament slot in the second link is refused");

    twoLinks(blob); blob[4] = 0;
    CHECK(refused(blob, TWO_LINKS), "Spoolman id 0 is refused");
    twoLinks(blob); blob[4] = 0xFE; blob[5] = 0xFF; blob[6] = 0xFF; blob[7] = 0xFF;
    CHECK(refused(blob, TWO_LINKS), "Spoolman id -2 is refused");
    twoLinks(blob); blob[4] = 0; blob[7] = 0x80;
    CHECK(refused(blob, TWO_LINKS), "the most negative Spoolman id is refused");
    twoLinks(blob); blob[4] = 0xFF; blob[5] = 0xFF; blob[6] = 0xFF; blob[7] = 0x7F;
    CHECK(ok.load(blob, TWO_LINKS) && holds(ok, T1, UID_A, INT32_MAX), "the largest Spoolman id loads");
    twoLinks(blob); blob[4] = 1;
    CHECK(ok.load(blob, TWO_LINKS) && holds(ok, T1, UID_A, 1), "Spoolman id 1 loads");

    twoLinks(blob); memcpy(blob + 8, "E0040100123456789", 17);
    CHECK(refused(blob, TWO_LINKS), "a uid with no terminator in its 17 bytes is refused");
    twoLinks(blob); blob[8] = 0;
    CHECK(refused(blob, TWO_LINKS), "a uid that starts with the terminator is refused");
    twoLinks(blob); memset(blob + 8, 0, 17);
    CHECK(refused(blob, TWO_LINKS), "a uid field of zeros is refused");
    twoLinks(blob); memset(blob + 25, 0, 23);
    CHECK(refused(blob, TWO_LINKS), "a link of zeros is refused");
    twoLinks(blob); blob[9] = 'a';
    CHECK(refused(blob, TWO_LINKS), "a lower-case uid is refused");
    twoLinks(blob); blob[9] = 'G';
    CHECK(refused(blob, TWO_LINKS), "a uid with a letter past F is refused");
    twoLinks(blob); blob[31 + 15] = ' ';
    CHECK(refused(blob, TWO_LINKS), "a blank as the 16th character of the second uid is refused");
    twoLinks(blob); blob[8 + 15] = 'F';
    CHECK(refused(blob, TWO_LINKS), "a hex digit after the terminator is refused");
    twoLinks(blob); blob[8 + 16] = 'F';
    CHECK(refused(blob, TWO_LINKS), "a hex digit in the last padding byte is refused");
    twoLinks(blob); blob[8 + 16] = 1;
    CHECK(refused(blob, TWO_LINKS), "any byte in the padding is refused");

    twoLinks(blob); blob[25] = 0; blob[26] = 0;
    CHECK(refused(blob, TWO_LINKS), "two links for one tray are refused");
    twoLinks(blob); putLink(blob + 25, 33, 6, 5, UID_A);
    CHECK(refused(blob, TWO_LINKS), "one uid in two trays is refused");

    twoLinks(blob); blob[31] = 'x';
    BambuTrayLinks t;
    CHECK(!t.load(blob, TWO_LINKS) && t.count() == 0 && unlinked(t, T1) && !t.slotFor(UID_A).valid,
          "a bad second link does not leave the good first one");
    CHECK(put(t, T1, UID_B, 2) && t.count() == 1 && holds(t, T1, UID_B, 2), "a table whose load was refused still works");
    twoLinks(blob);
    CHECK(t.load(blob, TWO_LINKS) && t.count() == 2 && holds(t, T1, UID_A, 5), "and takes a good blob afterwards");
}

int main() {
    printf("=== Bambu tray link tests ===\n");
    testScanThenFill();
    testNewerScanWins();
    testScanInput();
    testExpiry();
    testClockWrap();
    testMove();
    testSameTrayAgain();
    testSimilarUids();
    testRescanLeftInPlace();
    testUnknownFill();
    testEmptied();
    testReturn();
    testRemovalExpiry();
    testReconcile();
    testInvalidSlots();
    testTableFull();
    testSave();
    testSaveThenLoad();
    testLoadRefusesBadShape();
    testLoadRefusesBadLinks();
    printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
