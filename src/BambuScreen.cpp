#ifdef SPOOLSENSE_BAMBU

#include "BambuScreen.h"

void drawBambuScreenOnSprite(LGFX_Sprite& canvas, int yOffset, const BambuScreenState& state) {
    drawBambuScreen(canvas, yOffset, state);
}

#endif  // SPOOLSENSE_BAMBU
