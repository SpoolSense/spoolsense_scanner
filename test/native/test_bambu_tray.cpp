// Tray identity tests — #386. The numbers come from a P3C with an AMS 2 Pro
// (unit 0) and an AMS 3P (unit 33).
#include "BambuTray.h"
#include <cstdio>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

static bool is(const BambuSlot& s, int ams, int slot) { return s.valid && s.ams == ams && s.slot == slot; }

int main() {
    printf("=== Bambu tray identity tests ===\n");

    CHECK(is(BambuTray::fromSourceId(0x2103), 33, 3), "source 0x2103 is AMS 3P slot index 3");
    CHECK(is(BambuTray::fromSourceId(2), 0, 2), "source 2 is unit 0 slot index 2");
    CHECK(!BambuTray::fromSourceId(0xFFFF).valid, "source 0xFFFF means nothing loaded");
    CHECK(is(BambuTray::fromSourceId(0xFF00), 255, 0), "source 0xFF00 is an external spool");
    CHECK(!BambuTray::fromSourceId(0x10000).valid, "a source past 16 bits is refused");
    CHECK(!BambuTray::fromSourceId(0x00FE).valid && !BambuTray::fromSourceId(0x0004).valid,
          "a slot a 4-slot unit does not have is refused");
    CHECK(!BambuTray::fromSourceId(0x2107).valid, "the AMS 3P has seven slots, not eight");
    CHECK(!BambuTray::fromSourceId(0x8000).valid && !BambuTray::fromSourceId(0x2000).valid,
          "units that were never checked on hardware are refused");

    CHECK(is(BambuTray::fromMapping2(33, 3), 33, 3), "mapping pair 33/3");
    CHECK(is(BambuTray::fromMapping2(0, 2), 0, 2), "mapping pair 0/2");
    CHECK(!BambuTray::fromMapping2(255, 255).valid, "mapping pair 255/255 is an unused filament");
    CHECK(is(BambuTray::fromMapping2(254, 0), 254, 0), "mapping pair 254/0 is an external spool");
    CHECK(!BambuTray::fromMapping2(254, 1).valid && !BambuTray::fromMapping2(255, 1).valid,
          "an external spool has slot 0 only");
    CHECK(!BambuTray::fromMapping2(4, 0).valid && !BambuTray::fromMapping2(3, 4).valid,
          "a fifth 4-slot unit and a fifth slot are refused");
    CHECK(!BambuTray::fromMapping2(-1, 0).valid && !BambuTray::fromMapping2(0, -1).valid &&
          !BambuTray::fromMapping2(256, 0).valid, "out-of-range pairs are refused");

    CHECK(is(BambuTray::fromFlatIndex(2), 0, 2), "flat 2 is unit 0 slot index 2");
    CHECK(is(BambuTray::fromFlatIndex(15), 3, 3), "flat 15 is the last slot of the fourth AMS");
    CHECK(is(BambuTray::fromFlatIndex(40), 33, 3), "flat 40 is AMS 3P slot index 3");
    CHECK(is(BambuTray::fromFlatIndex(37), 33, 0) && is(BambuTray::fromFlatIndex(43), 33, 6),
          "flat 37 to 43 cover the seven AMS 3P slots");
    CHECK(is(BambuTray::fromFlatIndex(254), 254, 0) && is(BambuTray::fromFlatIndex(255), 255, 0),
          "flat 254 and 255 are the external spools");
    CHECK(!BambuTray::fromFlatIndex(-1).valid, "flat -1 is an unused filament");
    CHECK(!BambuTray::fromFlatIndex(16).valid && !BambuTray::fromFlatIndex(36).valid &&
          !BambuTray::fromFlatIndex(44).valid, "flat indexes this file does not know are refused");

    CHECK(BambuTray::same(BambuTray::fromSourceId(0x2103), BambuTray::fromFlatIndex(40)),
          "the three forms agree on one tray");
    CHECK(!BambuTray::same(BambuTray::fromMapping2(0, 2), BambuTray::fromMapping2(33, 2)),
          "the same slot in another unit is another tray");
    CHECK(!BambuTray::same(BambuTray::none(), BambuTray::none()), "an invalid slot matches nothing");

    printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
