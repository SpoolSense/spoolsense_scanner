// Bambu screen preview (#389): draws example states through the real
// drawBambuScreen into a fake canvas, the way the firmware does on boards
// without a framebuffer (eight 240x32 bands, stitched), and writes one PPM
// per state. bambu_screen_preview.py turns them into PNGs.
//
//   ./bambu_screen_preview <out_dir>
#include "BambuScreen.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace {

// 5x7 glyphs, one byte per row, bit 4 = left column. Drawn in a 6x8 cell like
// the display's built-in font; g j p q y sit one row lower to use the eighth
// row for their tails. A character missing here draws as a solid box.
struct Glyph {
    char c;
    uint8_t rows[7];
};

const Glyph FONT[] = {
    {' ', {0, 0, 0, 0, 0, 0, 0}},
    {'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}}, {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
    {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}}, {'D', {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},
    {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}}, {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}}, {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}}, {'J', {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}},
    {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}}, {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
    {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}}, {'N', {0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11}},
    {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}}, {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
    {'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}}, {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
    {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}}, {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}}, {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A}}, {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
    {'Y', {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}}, {'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
    {'a', {0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F}}, {'b', {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x1E}},
    {'c', {0x00, 0x00, 0x0E, 0x10, 0x10, 0x11, 0x0E}}, {'d', {0x01, 0x01, 0x0D, 0x13, 0x11, 0x11, 0x0F}},
    {'e', {0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E}}, {'f', {0x06, 0x09, 0x08, 0x1C, 0x08, 0x08, 0x08}},
    {'g', {0x00, 0x0F, 0x11, 0x11, 0x0F, 0x01, 0x0E}}, {'h', {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11}},
    {'i', {0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E}}, {'j', {0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C}},
    {'k', {0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12}}, {'l', {0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'m', {0x00, 0x00, 0x1A, 0x15, 0x15, 0x11, 0x11}}, {'n', {0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11}},
    {'o', {0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E}}, {'p', {0x00, 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10}},
    {'q', {0x00, 0x0F, 0x11, 0x11, 0x0F, 0x01, 0x01}}, {'r', {0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10}},
    {'s', {0x00, 0x00, 0x0E, 0x10, 0x0E, 0x01, 0x1E}}, {'t', {0x08, 0x08, 0x1C, 0x08, 0x08, 0x09, 0x06}},
    {'u', {0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0D}}, {'v', {0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'w', {0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A}}, {'x', {0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11}},
    {'y', {0x00, 0x11, 0x11, 0x11, 0x0F, 0x01, 0x0E}}, {'z', {0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F}},
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}}, {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}}, {'3', {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}}, {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}}, {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}}, {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
    {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}}, {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}},
    {'/', {0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00}}, {'?', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04}},
    {':', {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}}, {'\'', {0x0C, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00}},
    {'(', {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}}, {')', {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}},
    {'+', {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}}, {'%', {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}},
    {'_', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}}, {'!', {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04}},
    {',', {0x00, 0x00, 0x00, 0x00, 0x0C, 0x04, 0x08}}, {'#', {0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A}},
};

const uint8_t* glyphRows(char c) {
    static const uint8_t MISSING[7] = {0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F};
    for (const Glyph& g : FONT) {
        if (g.c == c) return g.rows;
    }
    return MISSING;
}

constexpr int SCREEN = 240;
constexpr int BAND_H = 32;

// A 240x32 band, clipped like an LGFX_Sprite of that size.
class FakeCanvas {
public:
    uint32_t px[BAND_H][SCREEN];

    void clear() { memset(px, 0, sizeof(px)); }

    void fillRect(int x, int y, int w, int h, uint32_t c) {
        for (int yy = y; yy < y + h; yy++) {
            for (int xx = x; xx < x + w; xx++) put(xx, yy, c);
        }
    }

    void drawRect(int x, int y, int w, int h, uint32_t c) {
        if (w <= 0 || h <= 0) return;
        fillRect(x, y, w, 1, c);
        fillRect(x, y + h - 1, w, 1, c);
        fillRect(x, y, 1, h, c);
        fillRect(x + w - 1, y, 1, h, c);
    }

    void setTextColor(uint32_t c) { textColor_ = c; }
    void setTextSize(int s) { textSize_ = s; }
    void setTextDatum(uint8_t d) { datum_ = d; }

    // Same datum arithmetic as LovyanGFX: bit 2 middle, bit 0 centre, bit 1 right.
    void drawString(const char* s, int x, int y) {
        const int n = static_cast<int>(strlen(s));
        const int w = n * 6 * textSize_, h = 8 * textSize_;
        if (datum_ & 4) y -= h >> 1;
        if (datum_ & 1) x -= w >> 1;
        else if (datum_ & 2) x -= w;
        for (int i = 0; i < n; i++) drawGlyph(s[i], x + i * 6 * textSize_, y);
    }

private:
    uint32_t textColor_ = 0xFFFFFF;
    int textSize_ = 1;
    uint8_t datum_ = 0;

    void put(int x, int y, uint32_t c) {
        if (x >= 0 && x < SCREEN && y >= 0 && y < BAND_H) px[y][x] = c;
    }

    void drawGlyph(char c, int x, int y) {
        const uint8_t* rows = glyphRows(c);
        if (strchr("gjpqy", c)) y += textSize_;
        for (int r = 0; r < 7; r++) {
            for (int col = 0; col < 5; col++) {
                if (rows[r] & (0x10 >> col)) fillRect(x + col * textSize_, y + r * textSize_, textSize_, textSize_, textColor_);
            }
        }
    }
};

FakeCanvas band;
uint32_t frame[SCREEN][SCREEN];

void renderBands(const BambuScreenState& s) {
    for (int bandY = 0; bandY < SCREEN; bandY += BAND_H) {
        band.clear();
        drawBambuScreen(band, bandY, s);
        for (int y = 0; y < BAND_H && bandY + y < SCREEN; y++) {
            memcpy(frame[bandY + y], band.px[y], sizeof(frame[0]));
        }
    }
}

// False when any write or the close failed, a full disk included.
bool writePpm(const std::string& path) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = fprintf(f, "P6\n%d %d\n255\n", SCREEN, SCREEN) > 0;
    for (int y = 0; ok && y < SCREEN; y++) {
        for (int x = 0; ok && x < SCREEN; x++) {
            const unsigned char rgb[3] = {static_cast<unsigned char>(frame[y][x] >> 16),
                                          static_cast<unsigned char>(frame[y][x] >> 8),
                                          static_cast<unsigned char>(frame[y][x])};
            ok = fwrite(rgb, 1, 3, f) == 3;
        }
    }
    if (ferror(f)) ok = false;
    if (fclose(f) != 0) ok = false;
    return ok;
}

// ---- example states ----------------------------------------------------------

using Phase = BambuScreenState::Phase;

BambuScreenTray spool(uint8_t ams, uint8_t slot, const char* type, uint32_t rgb, int32_t grams = -2) {
    BambuScreenTray t{};
    t.ams = ams;
    t.slot = slot;
    t.present = true;
    t.described = true;
    t.hasColor = true;
    t.color[0] = static_cast<uint8_t>(rgb >> 16);
    t.color[1] = static_cast<uint8_t>(rgb >> 8);
    t.color[2] = static_cast<uint8_t>(rgb);
    snprintf(t.type, sizeof(t.type), "%s", type);
    t.linked = grams != -2;
    t.gramsLeft = grams >= 0 ? grams : BambuScreenTray::GRAMS_UNKNOWN;
    return t;
}

BambuScreenTray emptySlot(uint8_t ams, uint8_t slot) {
    BambuScreenTray t{};
    t.ams = ams;
    t.slot = slot;
    t.gramsLeft = BambuScreenTray::GRAMS_UNKNOWN;
    return t;
}

BambuScreenTray unknownSpool(uint8_t ams, uint8_t slot) {
    BambuScreenTray t = emptySlot(ams, slot);
    t.present = true;
    return t;
}

// A linked spool the printer's setting disagrees with (both only on linked trays).
void flagMaterial(BambuScreenTray& t, const char* spoolType) {
    t.linked = true;
    snprintf(t.spoolType, sizeof(t.spoolType), "%s", spoolType);
    t.materialMismatch = true;
}

void flagColor(BambuScreenTray& t, uint32_t rgb) {
    t.linked = true;
    t.spoolHasColor = true;
    t.spoolColor[0] = static_cast<uint8_t>(rgb >> 16);
    t.spoolColor[1] = static_cast<uint8_t>(rgb >> 8);
    t.spoolColor[2] = static_cast<uint8_t>(rgb);
    t.colorMismatch = true;
}

BambuScreenState baseState(Phase phase) {
    BambuScreenState s{};
    s.phase = phase;
    s.activeIndex = BambuScreenState::NO_TRAY;
    return s;
}

void add(BambuScreenState& s, const BambuScreenTray& t) {
    if (s.trayCount < BambuScreenState::MAX_TRAYS) s.trays[s.trayCount++] = t;
}

void addOwnerTrays(BambuScreenState& s) {
    add(s, spool(0, 0, "PLA", 0xFFFFFF, 640));
    add(s, spool(0, 1, "PETG-CF", 0x101010));
    add(s, spool(0, 2, "PLA", 0xFFE100, 1000));
    add(s, emptySlot(0, 3));
    add(s, unknownSpool(33, 0));
    add(s, spool(33, 1, "PLA", 0xD32F2F));
    add(s, spool(33, 2, "PLA", 0xF06292, 812));
    add(s, spool(33, 3, "ABS", 0x1565C0));
    add(s, spool(33, 4, "TPU", 0x43A047));
    add(s, spool(33, 5, "PLA-AERO", 0x9E9E9E));
    add(s, spool(33, 6, "PLA", 0x000000));
}

void add3POnly(BambuScreenState& s) {
    add(s, spool(33, 0, "PLA", 0xFFFFFF, 950));
    add(s, spool(33, 1, "PLA", 0x000000));
    add(s, spool(33, 2, "PLA", 0xF06292, 812));
    add(s, spool(33, 3, "PETG", 0x1565C0));
    add(s, emptySlot(33, 4));
    add(s, spool(33, 5, "PLA-CF", 0x424242, 455));
    add(s, spool(33, 6, "PLA", 0xFFE100));
}

void setPrinting(BambuScreenState& s, int active) {
    s.phase = Phase::Printing;
    s.activeIndex = static_cast<int8_t>(active);
    s.trays[active].active = true;
    s.layer = 12;
    s.totalLayers = 80;
    s.usageKnown = true;
    s.activeUsedGrams = 12.3f;
    snprintf(s.job, sizeof(s.job), "christmas");
}

struct Example {
    const char* name;
    BambuScreenState state;
};

int buildExamples(Example* out) {
    int n = 0;
    BambuScreenState s = baseState(Phase::Idle);
    addOwnerTrays(s);
    out[n++] = {"01_owner_idle", s};

    BambuScreenState p = s;
    setPrinting(p, 6);
    out[n++] = {"02_owner_printing_linked", p};

    BambuScreenState u = s;
    setPrinting(u, 5);
    out[n++] = {"03_owner_printing_unlinked", u};

    BambuScreenState prep = s;
    prep.phase = Phase::Preparing;
    snprintf(prep.job, sizeof(prep.job), "christmas");
    out[n++] = {"04_owner_preparing", prep};

    BambuScreenState fin = s;
    fin.phase = Phase::Finished;
    out[n++] = {"05_owner_finished", fin};

    BambuScreenState staged = s;
    staged.staged = true;
    snprintf(staged.stagedType, sizeof(staged.stagedType), "PETG");
    out[n++] = {"06_owner_staged", staged};

    BambuScreenState off = s;
    off.phase = Phase::Offline;
    out[n++] = {"07_offline", off};

    BambuScreenState only3p = baseState(Phase::Idle);
    add3POnly(only3p);
    out[n++] = {"08_3p_idle", only3p};

    BambuScreenState only3pPrint = only3p;
    setPrinting(only3pPrint, 2);
    out[n++] = {"09_3p_printing", only3pPrint};

    BambuScreenState sixteen = baseState(Phase::Idle);
    const uint32_t colors[] = {0xFFFFFF, 0x000000, 0xFFE100, 0xD32F2F, 0xF06292, 0x1565C0, 0x43A047, 0xFF8F00};
    const char* types[] = {"PLA", "PETG", "ABS", "PLA-CF", "TPU", "ASA", "PETG-CF", "PLA"};
    for (int i = 0; i < 16; i++) {
        BambuScreenTray t = spool(static_cast<uint8_t>(i / 4), static_cast<uint8_t>(i % 4), types[i % 8], colors[i % 8],
                                  (i % 3 == 0) ? 200 + 75 * i : -2);
        add(sixteen, t);
    }
    out[n++] = {"10_sixteen_idle", sixteen};

    BambuScreenState sixteenPrint = sixteen;
    setPrinting(sixteenPrint, 9);
    out[n++] = {"11_sixteen_printing", sixteenPrint};

    out[n++] = {"12_zero_trays", baseState(Phase::Idle)};

    BambuScreenState ext = baseState(Phase::Idle);
    add(ext, spool(0, 0, "PLA", 0x43A047, 120));
    add(ext, spool(0, 1, "PETG-HF", 0xFFFFFF));
    add(ext, spool(0, 2, "PLA Silk+", 0xB0BEC5, 1250));
    add(ext, unknownSpool(0, 3));
    add(ext, spool(254, 0, "TPU-95A-HF-LONG", 0x6A1B9A, 330));
    out[n++] = {"13_ams_and_external", ext};

    BambuScreenState extOnly = baseState(Phase::Idle);
    add(extOnly, spool(254, 0, "PLA", 0xFF8F00, 730));
    out[n++] = {"14_external_only", extOnly};

    BambuScreenState extPrint = extOnly;
    setPrinting(extPrint, 0);
    extPrint.usageKnown = false;
    extPrint.layer = 0;
    extPrint.totalLayers = 0;
    out[n++] = {"15_external_printing_no_usage", extPrint};

    BambuScreenState printUnknown = s;
    setPrinting(printUnknown, 4);
    snprintf(printUnknown.job, sizeof(printUnknown.job), "a_rather_long_job_name_plate_1");
    out[n++] = {"16_printing_unknown_tray", printUnknown};

    BambuScreenState printStaged = p;
    printStaged.staged = true;
    out[n++] = {"17_printing_and_staged", printStaged};

    BambuScreenState printBlack = only3p;
    setPrinting(printBlack, 1);
    printBlack.trays[1].linked = true;
    printBlack.trays[1].gramsLeft = 2350;
    printBlack.activeUsedGrams = 1234.5f;
    printBlack.layer = 1234;
    printBlack.totalLayers = 2500;
    out[n++] = {"18_printing_black_big_numbers", printBlack};

    BambuScreenState printWhite = only3p;
    setPrinting(printWhite, 0);
    out[n++] = {"19_printing_white", printWhite};

    BambuScreenState four = baseState(Phase::Idle);
    for (int i = 0; i < 4; i++) add(four, s.trays[i]);
    out[n++] = {"20_one_ams", four};

    BambuScreenState eight = sixteen;
    eight.trayCount = 8;
    out[n++] = {"21_eight", eight};

    BambuScreenState prepActive = prep;
    prepActive.activeIndex = 6;
    prepActive.trays[6].active = true;
    out[n++] = {"22_preparing_active_tray", prepActive};

    // The owner's real case: AMS 1 slot 3 is set to white PETG, the spool is PC-ABS.
    BambuScreenState mat = s;
    mat.trays[2] = spool(0, 2, "PETG", 0xFFFFFF, 1000);
    flagMaterial(mat.trays[2], "PC-ABS");
    out[n++] = {"23_flag_material_idle", mat};

    BambuScreenState col = s;
    flagColor(col.trays[6], 0x2E7D32);
    out[n++] = {"24_flag_colour_idle", col};

    BambuScreenState both = s;
    flagMaterial(both.trays[2], "PC-ABS");
    flagColor(both.trays[2], 0x000000);
    flagColor(both.trays[6], 0x2E7D32);
    out[n++] = {"25_flag_both_idle", both};

    BambuScreenState flagPrint = mat;
    setPrinting(flagPrint, 2);
    out[n++] = {"26_flag_material_printing", flagPrint};

    BambuScreenState bothPrint = both;
    setPrinting(bothPrint, 2);
    out[n++] = {"27_flag_both_printing", bothPrint};

    BambuScreenState colPrint = col;
    setPrinting(colPrint, 6);
    out[n++] = {"28_flag_colour_printing", colPrint};

    BambuScreenState sixteenFlags = sixteen;
    flagMaterial(sixteenFlags.trays[0], "PETG-HF");
    flagColor(sixteenFlags.trays[6], 0x000000);
    flagMaterial(sixteenFlags.trays[12], "ABS");
    flagColor(sixteenFlags.trays[12], 0xFFFFFF);
    out[n++] = {"29_sixteen_three_flags", sixteenFlags};

    BambuScreenState sixteenFlagsPrint = sixteenFlags;
    setPrinting(sixteenFlagsPrint, 12);
    out[n++] = {"30_sixteen_flags_printing", sixteenFlagsPrint};

    BambuScreenState only3pFlags = only3p;
    flagMaterial(only3pFlags.trays[0], "PC-ABS");
    flagColor(only3pFlags.trays[5], 0xFFFFFF);
    setPrinting(only3pFlags, 5);
    only3pFlags.job[0] = '\0';
    out[n++] = {"31_3p_flags_printing_no_job", only3pFlags};

    BambuScreenState longFlag = s;
    flagMaterial(longFlag.trays[6], "TPU-95A-HF-LONG");
    flagColor(longFlag.trays[6], 0x000000);
    setPrinting(longFlag, 6);
    out[n++] = {"32_flag_long_spool_name", longFlag};
    return n;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <out_dir>\n", argv[0]);
        return 2;
    }
    static Example examples[48];
    const int n = buildExamples(examples);
    for (int i = 0; i < n; i++) {
        renderBands(examples[i].state);
        const std::string path = std::string(argv[1]) + "/" + examples[i].name + ".ppm";
        if (!writePpm(path)) {
            fprintf(stderr, "cannot write %s\n", path.c_str());
            return 1;
        }
        printf("%s\n", path.c_str());
    }
    return 0;
}
