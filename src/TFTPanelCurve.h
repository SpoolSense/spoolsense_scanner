#ifndef TFT_PANEL_CURVE_H
#define TFT_PANEL_CURVE_H

#include <stddef.h>
#include <stdint.h>

// Brightness correction for the "st7789p" panel type (newer 1.54" 240x240
// modules built on ST7789P3 glass).
//
// With the right power and gamma registers these panels show an even ramp,
// but a flatter one than the colours of this firmware are made for: measured
// from photos of a step chart, about gamma 1.4 where 2.2 is expected, so a
// dark navy header comes out medium blue and every filament colour looks
// pale. The frame is therefore passed through this curve (input ^ 1.6)
// before it goes to the panel. Black and white stay where they are.

namespace TFTPanelCurve {

// Output code for each 5-bit (red, blue) and 6-bit (green) input code:
// round(max * (code / max) ^ 1.6).
constexpr uint8_t CURVE5[32] = {0,  0,  0,  1,  1,  2,  2,  3,  4,  4,  5,  6,  7,  8,  9,  10,
                                11, 12, 13, 14, 15, 17, 18, 19, 21, 22, 23, 25, 26, 28, 29, 31};
constexpr uint8_t CURVE6[64] = {0,  0,  0,  0,  1,  1,  1,  2,  2,  3,  3,  4,  4,  5,  6,  6,
                                7,  8,  8,  9,  10, 11, 12, 13, 13, 14, 15, 16, 17, 18, 19, 20,
                                21, 22, 23, 25, 26, 27, 28, 29, 30, 32, 33, 34, 35, 37, 38, 39,
                                41, 42, 44, 45, 46, 48, 49, 51, 52, 54, 55, 57, 58, 60, 61, 63};

// One RGB565 pixel in natural bit order.
constexpr uint16_t correct565(uint16_t pixel) {
    return static_cast<uint16_t>((CURVE5[pixel >> 11] << 11) | (CURVE6[(pixel >> 5) & 63] << 5) |
                                 CURVE5[pixel & 31]);
}

// A 16-bit sprite buffer as LovyanGFX keeps it: each pixel with its two bytes
// swapped, ready to go out on the bus.
inline void correctSwapped565(uint16_t* pixels, size_t count) {
    for (size_t i = 0; i < count; i++) {
        const uint16_t natural = static_cast<uint16_t>((pixels[i] >> 8) | (pixels[i] << 8));
        const uint16_t out = correct565(natural);
        pixels[i] = static_cast<uint16_t>((out >> 8) | (out << 8));
    }
}

}  // namespace TFTPanelCurve

#endif // TFT_PANEL_CURVE_H
