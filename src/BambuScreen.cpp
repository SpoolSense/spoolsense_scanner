#ifdef SPOOLSENSE_BAMBU

#include "BambuScreen.h"

void drawBambuScreenOnSprite(LGFX_Sprite& canvas, int yOffset, const BambuScreenState& state) {
    // The layout measures text in the built-in 6x8 font; a strip sprite keeps
    // whatever font the previous screen left on it.
    canvas.setFont(&fonts::Font0);
    drawBambuScreen(canvas, yOffset, state);
}

#endif  // SPOOLSENSE_BAMBU
