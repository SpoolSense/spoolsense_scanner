// Printer frame loss tests — #389. A lost printer frame is asked for again
// until a frame at least as new is drawn.
#include "BambuFrameLoss.h"
#include <cstdio>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

int main() {
    printf("=== Bambu frame loss tests ===\n");
    BambuFrameLoss f;
    const uint32_t a = f.sent();
    f.drawn(a);
    CHECK(!f.take(), "a drawn frame leaves nothing lost");

    // The review of be4fb01: frame a is queued, frame b is turned away, then
    // a is drawn. The newest screen is still missing.
    const uint32_t older = f.sent();
    const uint32_t newer = f.sent();
    f.lost(newer);
    f.drawn(older);
    CHECK(f.take(), "an older frame drawn after a newer one was lost does not hide the loss");
    CHECK(!f.take(), "and the loss is taken once");

    const uint32_t c = f.sent();
    const uint32_t d = f.sent();
    f.lost(c);
    f.drawn(d);
    CHECK(!f.take(), "a newer frame drawn makes up for an older loss");

    const uint32_t e = f.sent();
    f.lost(e);
    f.lost(e - 1);
    f.drawn(e - 1);
    CHECK(f.take(), "a later report of an older loss does not lower the mark");

    const uint32_t g = f.sent();
    f.lost(g);
    f.drawn(g);
    CHECK(!f.take() && f.sent() > g, "the lost frame itself, drawn later, clears it; numbers keep rising");
    printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
