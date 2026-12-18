// Native tests for TFTPanelCurve: the brightness correction of the "st7789p"
// panel type.
#include "../../src/TFTPanelCurve.h"

#include <cmath>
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

static bool matchesFormula(const uint8_t* table, int max) {
    for (int code = 0; code <= max; code++) {
        const long expected = lround(max * pow(static_cast<double>(code) / max, 1.6));
        if (table[code] != expected) return false;
    }
    return true;
}

static bool neverFalls(const uint8_t* table, int max) {
    for (int code = 1; code <= max; code++) {
        if (table[code] < table[code - 1] || table[code] > code) return false;
    }
    return true;
}

int main() {
    using namespace TFTPanelCurve;
    printf("=== TFTPanelCurve ===\n");
    CHECK(matchesFormula(CURVE5, 31), "the 5-bit table is input ^ 1.6");
    CHECK(matchesFormula(CURVE6, 63), "the 6-bit table is input ^ 1.6");
    CHECK(neverFalls(CURVE5, 31) && neverFalls(CURVE6, 63), "a brighter input is never darker, and nothing gets brighter");
    CHECK(CURVE5[0] == 0 && CURVE6[0] == 0 && CURVE5[31] == 31 && CURVE6[63] == 63, "black and full stay where they are");

    CHECK(correct565(0x0000) == 0x0000 && correct565(0xFFFF) == 0xFFFF, "black and white pixels are unchanged");
    CHECK(correct565(0xF800) == 0xF800 && correct565(0x07E0) == 0x07E0 && correct565(0x001F) == 0x001F,
          "pure red, green and blue are unchanged");
    // The header colour 0x1A1A2E is 3/6/5 in 565: it must come out nearly black.
    CHECK(correct565((3 << 11) | (6 << 5) | 5) == ((1 << 11) | (1 << 5) | 2), "a dark navy becomes darker, channel by channel");
    // 0xDE4343 is 27/16/8: red stays strong, the green and blue in it drop.
    CHECK(correct565((27 << 11) | (16 << 5) | 8) == ((25 << 11) | (7 << 5) | 4), "a mid red loses its grey part");

    uint16_t pixels[4] = {0x0000, 0xFFFF, 0xC518, 0x08DA};  // the last two are 0x18C5 and 0xDA08 swapped
    correctSwapped565(pixels, 3);
    CHECK(pixels[0] == 0x0000 && pixels[1] == 0xFFFF, "swapped black and white are unchanged");
    const uint16_t navy = correct565(0x18C5);
    CHECK(pixels[2] == static_cast<uint16_t>((navy >> 8) | (navy << 8)), "a swapped pixel is corrected and swapped back");
    CHECK(pixels[3] == 0x08DA, "pixels past the count are not touched");
    correctSwapped565(pixels, 0);
    CHECK(pixels[0] == 0x0000, "a count of zero does nothing");

    if (failures == 0) {
        printf("ALL PASSED (0 failures)\n");
        return 0;
    }
    printf("FAILED (%d failures)\n", failures);
    return 1;
}
