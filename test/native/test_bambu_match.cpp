// Native tests for BambuMatch (issue #389): does the linked spool agree with
// what the printer has set for its tray?
#include "../../src/BambuMatch.h"

#include <cstdio>

static int failures = 0;

#define CHECK(cond, name)                          \
    do {                                           \
        if (cond) {                                \
            printf("  PASS %s\n", name);           \
        } else {                                   \
            printf("  FAIL %s (line %d)\n", name, __LINE__); \
            failures++;                            \
        }                                          \
    } while (0)

using BambuMatch::Verdict;

static bool same(const char* spool, const char* printer) {
    return BambuMatch::material(spool, printer) == Verdict::Same;
}
static bool different(const char* spool, const char* printer) {
    return BambuMatch::material(spool, printer) == Verdict::Different;
}

static void testMaterial() {
    CHECK(same("PLA", "PLA") && same("pla", "PLA") && same(" PLA ", "PLA"), "case and blanks do not matter");
    CHECK(same("PET-G", "PETG") && same("PETG", "PET-G") && same("PET_G", "PETG"), "separators do not matter");
    CHECK(same("PLA+", "PLA") && same("PLA Silk", "PLA") && same("PLA-CF", "PLA"),
          "a finish or a filler on the spool still matches the plain type");
    CHECK(same("PLA", "PLA-S") && same("PETG", "PETG-CF"), "and the other way round");
    CHECK(same("PC-ABS", "ABS") && same("PC-ABS", "PC"), "a blend matches either of its parts");
    CHECK(same("PA6", "PA") && same("PA12-CF", "PA-CF") && same("PA6-CF", "PA"), "a grade number does not matter");
    CHECK(same("TPU 95A", "TPU"), "a hardness on the spool does not matter");
    CHECK(same("CF-PLA", "PLA-CF"), "the same parts in another order match");
    CHECK(same("PET-G", "PETG-CF") && same("PETG-CF", "PET-G") && same("PET-G-CF", "PETG-CF") &&
              same("PET G", "PETG CF"),
          "PET-G is PETG also next to a filler");

    CHECK(different("PC-ABS", "PETG"), "PC-ABS in a PETG slot is flagged");
    CHECK(different("PLA", "PETG") && different("PETG", "PLA"), "PLA against PETG is flagged both ways");
    CHECK(different("ABS", "ASA"), "ABS against ASA is flagged");
    CHECK(different("HIPS", "PS"), "a name is not matched inside another name");
    CHECK(different("PLA-CF", "PETG-CF"), "a shared filler alone is not enough");
    CHECK(different("PLA-CF", "PET-G-CF") && different("PET-G", "PLA-CF") && different("PET-GF", "PETG"),
          "joining PET-G does not make other names match");
    CHECK(different("95A", "TPU"), "a lone number part does not match a material");

    CHECK(BambuMatch::material("", "PLA") == Verdict::Unknown, "no spool material is unknown");
    CHECK(BambuMatch::material("PLA", "") == Verdict::Unknown, "no printer material is unknown");
    CHECK(BambuMatch::material("--", "PLA") == Verdict::Unknown, "only separators is unknown");
    CHECK(BambuMatch::material(nullptr, "PLA") == Verdict::Unknown && BambuMatch::material("PLA", nullptr) == Verdict::Unknown,
          "a missing name is unknown");
    CHECK(BambuMatch::material("A-B-C-D-E-F-G-H-I-J-K", "PLA") == Verdict::Different,
          "more parts than the limit are handled");
    CHECK(BambuMatch::material("PLAPLAPLAPLAPLAPLAPLAPLAPLAPLA", "PLA") == Verdict::Different,
          "an over-long name is cut, not overrun");
}

static Verdict color(unsigned a, unsigned b) {
    const uint8_t x[3] = {uint8_t(a >> 16), uint8_t(a >> 8), uint8_t(a)};
    const uint8_t y[3] = {uint8_t(b >> 16), uint8_t(b >> 8), uint8_t(b)};
    return BambuMatch::color(true, x, true, y);
}

static void testColor() {
    CHECK(color(0x121111, 0x000000) == Verdict::Same, "black and near black match");
    CHECK(color(0xDE4343, 0xC00000) == Verdict::Same && color(0xDE4343, 0xFF0000) == Verdict::Same,
          "the printer's red and other reds match");
    CHECK(color(0x56B7E6, 0x0086D6) == Verdict::Same && color(0x0000FF, 0x3600FA) == Verdict::Same,
          "blues of two brands match");
    CHECK(color(0xFFFFFF, 0xF0F0E0) == Verdict::Same, "white and ivory match");
    CHECK(color(0x121111, 0xFFFFFF) == Verdict::Different, "black in a white slot is flagged");
    CHECK(color(0xFFFFFF, 0x000000) == Verdict::Different, "and white in a black slot");
    CHECK(color(0xDE4343, 0xFF8C00) == Verdict::Different, "red against orange is flagged");
    CHECK(color(0xF330F9, 0xFF69B4) == Verdict::Different, "magenta against pink is flagged");
    CHECK(color(0x00AE42, 0xDE4343) == Verdict::Different, "green against red is flagged");
    const uint8_t a[3] = {0, 0, 0};
    const uint8_t b[3] = {255, 255, 255};
    CHECK(BambuMatch::color(false, a, true, b) == Verdict::Unknown && BambuMatch::color(true, a, false, b) == Verdict::Unknown,
          "an unknown colour on either side is unknown");
    CHECK(BambuMatch::colorDistance(a, a) == 0.0f, "a colour has no distance to itself");
    CHECK(BambuMatch::colorDistance(a, b) > 99.0f && BambuMatch::colorDistance(a, b) < 101.0f,
          "black to white is about 100");
}

int main() {
    printf("=== BambuMatch ===\n");
    testMaterial();
    testColor();
    if (failures == 0) {
        printf("ALL PASSED (0 failures)\n");
        return 0;
    }
    printf("FAILED (%d failures)\n", failures);
    return 1;
}
