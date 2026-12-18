// Native tests for spoolmanRemainingGrams: the grams getSpoolDetails() takes
// from a Spoolman spool record.
#include "../../src/SpoolmanWeight.h"

#include <cstdio>

static int failures = 0;

#define CHECK(cond, name)                                    \
    do {                                                     \
        if (cond) {                                          \
            printf("  PASS %s\n", name);                     \
        } else {                                             \
            printf("  FAIL %s (line %d)\n", name, __LINE__); \
            failures++;                                      \
        }                                                    \
    } while (0)

int main() {
    printf("=== Spoolman remaining weight ===\n");
    CHECK(spoolmanRemainingGrams(true, 0.0f, 1000.0f, 0.0f) == 0.0f, "a reported 0 g stays 0 g");
    CHECK(spoolmanRemainingGrams(true, 0.0f, 1000.0f, 250.0f) == 0.0f, "a reported 0 g is not recalculated from used");
    CHECK(spoolmanRemainingGrams(true, 812.5f, 1000.0f, 100.0f) == 812.5f, "a reported weight is kept as it is");
    CHECK(spoolmanRemainingGrams(false, 0.0f, 1000.0f, 250.0f) == 750.0f, "no reported weight: initial minus used");
    CHECK(spoolmanRemainingGrams(false, 0.0f, 1000.0f, 1200.0f) == 0.0f, "no reported weight: never below 0 g");
    if (failures == 0) {
        printf("ALL PASSED (0 failures)\n");
        return 0;
    }
    printf("FAILED (%d failures)\n", failures);
    return 1;
}
