// Usage tracker tests — #386. The printer's layer_num is the layer being
// printed, counted from 1; table layers are counted from 0.
#include "BambuUsageTracker.h"
#include <cmath>
#include <cstdio>
#include <cstring>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

static bool near(double a, double b, double tol = 1e-5) { return std::fabs(a - b) <= tol; }

static const BambuUsageRow ROWS[] = {
    {0, 0, 1.0f}, {1, 0, 2.0f}, {1, 3, 0.5f}, {2, 3, 0.25f}, {4, 0, 4.0f},
};
static const size_t ROW_COUNT = sizeof(ROWS) / sizeof(ROWS[0]);

static const BambuSlot BLACK = BambuTray::fromMapping2(33, 3);
static const BambuSlot WHITE = BambuTray::fromMapping2(0, 2);
static const BambuSlot SLOTS[] = {BLACK, BambuTray::none(), BambuTray::none(), WHITE};

static void testLayerByLayer() {
    BambuUsageTracker t;
    t.begin(ROWS, ROW_COUNT, SLOTS, 4);

    t.onLayer(0);
    t.onLayer(1);
    CHECK(t.rowsBooked() == 0 && t.trayCount() == 0, "nothing is booked while layer 1 prints");

    t.onLayer(2);
    CHECK(near(t.gramsFor(BLACK), 1.0) && near(t.gramsFor(WHITE), 0.0), "layer 2 starting books table layer 0");

    t.onLayer(3);
    CHECK(near(t.gramsFor(BLACK), 3.0) && near(t.gramsFor(WHITE), 0.5), "layer 3 starting books table layer 1");

    t.onLayer(2);
    CHECK(near(t.gramsFor(BLACK), 3.0) && t.rowsBooked() == 3, "a lower layer number books nothing twice");

    t.onLayer(5);
    CHECK(near(t.gramsFor(WHITE), 0.75) && near(t.gramsFor(BLACK), 3.0),
          "a jump books every finished layer, not the one printing");

    t.onFinished();
    CHECK(near(t.gramsFor(BLACK), 7.0) && near(t.gramsFor(WHITE), 0.75) && t.closed() && t.rowsBooked() == ROW_COUNT,
          "a finished print books the whole table");

    t.onLayer(9);
    t.onStopped(9);
    CHECK(near(t.gramsFor(BLACK), 7.0), "nothing is booked after the print is closed");
    CHECK(t.trayCount() == 2 && near(t.unmappedGrams(), 0.0), "two trays, nothing unmapped");
}

static void testStopped() {
    BambuUsageTracker t;
    t.begin(ROWS, ROW_COUNT, SLOTS, 4);
    t.onLayer(2);
    t.onStopped(2);
    CHECK(near(t.gramsFor(BLACK), 3.0) && near(t.gramsFor(WHITE), 0.5) && t.closed(),
          "a stop in layer 2 books layers 1 and 2, nothing later");

    t.onLayer(5);
    t.onFinished();
    CHECK(near(t.gramsFor(BLACK), 3.0) && near(t.gramsFor(WHITE), 0.5) && t.rowsBooked() == 3,
          "layer reports and a finish after a stop book nothing more");

    t.onStopped(5);
    CHECK(near(t.gramsFor(BLACK), 3.0) && near(t.gramsFor(WHITE), 0.5) && t.rowsBooked() == 3,
          "a second stop books nothing more");

    t.begin(ROWS, ROW_COUNT, SLOTS, 4);
    t.onStopped(0);
    CHECK(t.rowsBooked() == 0 && t.closed(), "a stop before the first layer books nothing");

    t.begin(ROWS, ROW_COUNT, SLOTS, 4);
    t.onStopped(3);
    CHECK(near(t.gramsFor(BLACK), 3.0) && near(t.gramsFor(WHITE), 0.75),
          "a stop with no layer reports before it still books up to that layer");
}

static void testUnmapped() {
    const BambuSlot onlyBlack[] = {BLACK};
    BambuUsageTracker t;
    t.begin(ROWS, ROW_COUNT, onlyBlack, 1);
    t.onFinished();
    CHECK(near(t.gramsFor(BLACK), 7.0) && near(t.unmappedGrams(), 0.75) && t.trayCount() == 1,
          "a filament past the map goes to unmapped, never to a tray");

    const BambuSlot whiteUnknown[] = {BLACK, BambuTray::none(), BambuTray::none(), BambuTray::none()};
    t.begin(ROWS, ROW_COUNT, whiteUnknown, 4);
    t.onFinished();
    CHECK(near(t.unmappedGrams(), 0.75) && near(t.gramsFor(WHITE), 0.0),
          "a filament with an invalid slot goes to unmapped");

    BambuUsageRow many[BambuUsageTracker::MAX_TRAYS + 1];
    BambuSlot slots[BambuUsageTracker::MAX_TRAYS + 1];
    for (size_t i = 0; i <= BambuUsageTracker::MAX_TRAYS; i++) {
        many[i] = {0, static_cast<uint8_t>(i), 1.0f};
        slots[i] = i < 16 ? BambuTray::fromMapping2(static_cast<int>(i / 4), static_cast<int>(i % 4))
                          : BambuTray::fromMapping2(33, 0);
    }
    bool allValid = true;
    for (size_t i = 0; i <= BambuUsageTracker::MAX_TRAYS; i++) allValid = allValid && slots[i].valid;
    t.begin(many, BambuUsageTracker::MAX_TRAYS + 1, slots, BambuUsageTracker::MAX_TRAYS + 1);
    t.onFinished();
    CHECK(allValid && t.trayCount() == BambuUsageTracker::MAX_TRAYS && near(t.unmappedGrams(), 1.0),
          "a valid tray past the table limit goes to unmapped");
}

static void testWithCounter() {
    const char* gcode =
        "; filament_density: 1.0,1.0,1.0,1.27\n"
        "; filament_diameter: 1.75,1.75,1.75,1.75\n"
        "M620 S0A\n"
        "; CHANGE_LAYER\n"
        "G1 X1 E100\n"
        "; CHANGE_LAYER\n"
        "G1 X2 E40\n"
        "M620 S3A\n"
        "G1 X3 E50\n"
        "; CHANGE_LAYER\n"
        "M620 S0A\n"
        "G1 X4 E2\n";
    BambuUsageRow rows[8];
    BambuGcodeUsage counter(rows, 8);
    counter.feed(gcode, strlen(gcode));
    CHECK(counter.finish(), "the counter accepts the job");

    BambuUsageTracker t;
    t.begin(rows, counter.rowCount(), SLOTS, 4);
    t.onLayer(1);
    t.onLayer(2);
    t.onStopped(2);
    CHECK(near(t.gramsFor(BLACK), 140 * 0.002405282) && near(t.gramsFor(WHITE), 50 * 0.002405282 * 1.27),
          "counter and tracker together: a stop in layer 2 leaves out layer 3");
}

int main() {
    printf("=== Bambu usage tracker tests ===\n");
    testLayerByLayer();
    testStopped();
    testUnmapped();
    testWithCounter();
    printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
