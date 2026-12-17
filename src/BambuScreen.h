#ifndef BAMBU_SCREEN_H
#define BAMBU_SCREEN_H

// BambuScreen: draws the Bambu direct mode screen (issue #389) from the boxes
// and texts BambuScreenLayout decides. One template serves the firmware's
// LGFX_Sprite and the native preview's fake canvas, which needs only:
//
//   fillRect(x, y, w, h, uint32_t rgb888)
//   drawRect(x, y, w, h, uint32_t rgb888)
//   setTextColor(uint32_t rgb888)
//   setTextSize(int)
//   setTextDatum(TL_DATUM | ML_DATUM | MC_DATUM | MR_DATUM)
//   drawString(const char*, x, y)   built-in 6x8 font
//
// Body contract of TFTManager::render240Frame: the full virtual 240x240 frame
// shifted up by yOffset, never reading the canvas size, cheap enough to run
// once per 32-row band.

#include "BambuScreenLayout.h"
#include "BambuScreenTypes.h"

#ifdef NATIVE_TEST
// The native build has no display library: the same names, same values.
enum BambuNativeTextDatum : uint8_t { TL_DATUM = 0, ML_DATUM = 4, MC_DATUM = 5, MR_DATUM = 6 };
#else
#include <LovyanGFX.hpp>
#endif

template <class Canvas>
void drawBambuScreen(Canvas& canvas, int yOffset, const BambuScreenState& state) {
    namespace L = BambuScreenLayout;
    const L::Layout layout = L::layoutFor(state);

    L::forEachBox(state, layout, [&](const L::Box& b) {
        if (b.rect.bottom() <= yOffset) return;
        if (b.filled) canvas.fillRect(b.rect.x, b.rect.y - yOffset, b.rect.w, b.rect.h, b.color);
        else canvas.drawRect(b.rect.x, b.rect.y - yOffset, b.rect.w, b.rect.h, b.color);
    });

    L::forEachText(state, layout, [&](const L::TextItem& t) {
        if (L::textRect(t).bottom() <= yOffset) return;
        int x, y;
        L::anchorPoint(t, x, y);
        canvas.setTextColor(t.color);
        canvas.setTextSize(t.size);
        switch (t.anchor) {
            case L::Anchor::TopLeft: canvas.setTextDatum(TL_DATUM); break;
            case L::Anchor::MiddleLeft: canvas.setTextDatum(ML_DATUM); break;
            case L::Anchor::MiddleCenter: canvas.setTextDatum(MC_DATUM); break;
            case L::Anchor::MiddleRight: canvas.setTextDatum(MR_DATUM); break;
        }
        canvas.drawString(t.text, x, y - yOffset);
    });
}

#if defined(SPOOLSENSE_BAMBU) && !defined(NATIVE_TEST)
// The firmware's instance, for TFTManager:
//   render240Frame([&](LGFX_Sprite& c, int y) { drawBambuScreenOnSprite(c, y, state); });
void drawBambuScreenOnSprite(LGFX_Sprite& canvas, int yOffset, const BambuScreenState& state);
#endif

#endif  // BAMBU_SCREEN_H
