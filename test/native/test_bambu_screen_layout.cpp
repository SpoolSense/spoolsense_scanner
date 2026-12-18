// Bambu screen layout tests — #389. Geometry and wording of the printer view:
// everything inside the screen, nothing overlapping, every text inside its
// box at its size, readable on its background, and the screen drawn in
// 32-row bands identical to one drawn whole.
#include "BambuScreen.h"
#include "BambuScreenLayout.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace L = BambuScreenLayout;
using Phase = BambuScreenState::Phase;

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

// ---- states -----------------------------------------------------------------

static BambuScreenTray spool(uint8_t ams, uint8_t slot, const char* type, uint32_t rgb, int32_t grams = -2) {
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

static BambuScreenTray emptySlot(uint8_t ams, uint8_t slot) {
    BambuScreenTray t{};
    t.ams = ams;
    t.slot = slot;
    t.gramsLeft = BambuScreenTray::GRAMS_UNKNOWN;
    return t;
}

static BambuScreenTray unknownSpool(uint8_t ams, uint8_t slot) {
    BambuScreenTray t = emptySlot(ams, slot);
    t.present = true;
    return t;
}

static BambuScreenState base(Phase phase = Phase::Idle) {
    BambuScreenState s{};
    s.phase = phase;
    s.activeIndex = BambuScreenState::NO_TRAY;
    return s;
}

static void add(BambuScreenState& s, const BambuScreenTray& t) { s.trays[s.trayCount++] = t; }

// The owner's printer: a 4-slot AMS and the 7-slot AMS 3P, 11 trays.
static BambuScreenState owner() {
    BambuScreenState s = base();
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
    return s;
}

static BambuScreenState only3P() {
    BambuScreenState s = base();
    const char* types[] = {"PLA", "PLA", "PETG", "ABS", "PLA-CF", "TPU", "ASA"};
    for (int i = 0; i < 7; i++) add(s, spool(33, static_cast<uint8_t>(i), types[i], 0x3060C0 + i * 0x101010));
    return s;
}

// `units` AMS units of 4, every third tray linked.
static BambuScreenState amsUnits(int trays) {
    BambuScreenState s = base();
    const uint32_t colors[] = {0xFFFFFF, 0x000000, 0xFFE100, 0xD32F2F, 0xF06292, 0x1565C0, 0x43A047, 0xFF8F00};
    const char* types[] = {"PLA", "PETG", "ABS", "PLA-CF", "TPU", "ASA", "PETG-CF", "PLA-AERO"};
    for (int i = 0; i < trays; i++) {
        add(s, spool(static_cast<uint8_t>(i / 4), static_cast<uint8_t>(i % 4), types[i % 8], colors[i % 8],
                     i % 3 == 0 ? 100 * i : -2));
    }
    return s;
}

static void flagMaterial(BambuScreenTray& t, const char* spoolType) {
    t.linked = true;
    snprintf(t.spoolType, sizeof(t.spoolType), "%s", spoolType);
    t.materialMismatch = true;
}

static void flagColor(BambuScreenTray& t) {
    t.linked = true;
    t.spoolHasColor = true;
    t.colorMismatch = true;
}

// The owner's real case: AMS 1 slot 3 is set to white PETG, the spool is PC-ABS.
static BambuScreenState ownerMaterialFlag() {
    BambuScreenState s = owner();
    s.trays[2] = spool(0, 2, "PETG", 0xFFFFFF, 1000);
    flagMaterial(s.trays[2], "PC-ABS");
    return s;
}

static void printFrom(BambuScreenState& s, int index) {
    s.phase = Phase::Printing;
    s.activeIndex = static_cast<int8_t>(index);
    s.trays[index].active = true;
    s.layer = 12;
    s.totalLayers = 80;
    s.usageKnown = true;
    s.activeUsedGrams = 12.3f;
    snprintf(s.job, sizeof(s.job), "christmas");
}

// ---- what a state draws -------------------------------------------------------

struct Frame {
    L::Layout layout;
    std::vector<L::Box> boxes;
    std::vector<L::TextItem> texts;
};

static Frame frameOf(const BambuScreenState& s) {
    Frame f;
    f.layout = L::layoutFor(s);
    L::forEachBox(s, f.layout, [&](const L::Box& b) { f.boxes.push_back(b); });
    L::forEachText(s, f.layout, [&](const L::TextItem& t) { f.texts.push_back(t); });
    return f;
}

static const L::TextItem* findText(const Frame& f, const char* text) {
    for (const L::TextItem& t : f.texts) {
        if (strcmp(t.text, text) == 0) return &t;
    }
    return nullptr;
}

static bool hasText(const Frame& f, const char* text) { return findText(f, text) != nullptr; }

static bool anyTextContains(const Frame& f, const char* part) {
    for (const L::TextItem& t : f.texts) {
        if (strstr(t.text, part)) return true;
    }
    return false;
}

// Every caller needs the cell: a tray without one stops the run as a failure
// rather than reading through a null pointer.
static const L::Cell* cellOf(const Frame& f, int tray) {
    for (int i = 0; i < f.layout.cellCount; i++) {
        if (f.layout.cells[i].tray == tray) return &f.layout.cells[i];
    }
    printf("  FAIL tray %d has no cell; stopping\n", tray);
    exit(1);
}

static std::vector<const L::TextItem*> textsIn(const Frame& f, const L::Rect& r) {
    std::vector<const L::TextItem*> out;
    for (const L::TextItem& t : f.texts) {
        if (L::contains(r, L::textRect(t))) out.push_back(&t);
    }
    return out;
}

// The colour under a text: the last filled box drawn that covers it.
static uint32_t backgroundOf(const Frame& f, const L::Rect& r) {
    uint32_t bg = 0x000000;
    for (const L::Box& b : f.boxes) {
        if (b.filled && L::contains(b.rect, r)) bg = b.color;
    }
    return bg;
}

static double channel(uint32_t c) {
    const double v = c / 255.0;
    return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
}

static double luminance(uint32_t rgb) {
    return 0.2126 * channel((rgb >> 16) & 0xFF) + 0.7152 * channel((rgb >> 8) & 0xFF) + 0.0722 * channel(rgb & 0xFF);
}

static double contrast(uint32_t a, uint32_t b) {
    double la = luminance(a), lb = luminance(b);
    if (la < lb) std::swap(la, lb);
    return (la + 0.05) / (lb + 0.05);
}

// ---- rules every screen keeps ---------------------------------------------------

static const L::Rect SCREEN{0, 0, L::SCREEN_W, L::SCREEN_H};

static bool boxesInside(const Frame& f) {
    for (const L::Box& b : f.boxes) {
        if (b.rect.w <= 0 || b.rect.h <= 0 || !L::contains(SCREEN, b.rect)) return false;
    }
    return true;
}

static bool cellsApart(const Frame& f) {
    for (int i = 0; i < f.layout.cellCount; i++) {
        const L::Rect& a = f.layout.cells[i].rect;
        if (a.w <= 0 || a.h <= 0 || !L::contains(SCREEN, a)) return false;
        if (L::overlaps(a, f.layout.header) || (f.layout.mode == L::Mode::Printing && L::overlaps(a, f.layout.card))) {
            return false;
        }
        for (int j = i + 1; j < f.layout.cellCount; j++) {
            if (L::overlaps(a, f.layout.cells[j].rect)) return false;
        }
        for (int j = 0; j < f.layout.labelCount; j++) {
            if (L::overlaps(a, f.layout.labels[j].box)) return false;
        }
    }
    return true;
}

static bool eachTrayOnce(const Frame& f, int trays) {
    if (f.layout.mode == L::Mode::Message) return f.layout.cellCount == 0;
    if (f.layout.cellCount != trays) return false;
    for (int t = 0; t < trays; t++) {
        int seen = 0;
        for (int i = 0; i < f.layout.cellCount; i++) seen += f.layout.cells[i].tray == t;
        if (seen != 1) return false;
    }
    return true;
}

static bool textsFit(const Frame& f) {
    for (const L::TextItem& t : f.texts) {
        const L::Rect r = L::textRect(t);
        if (!t.text[0] || t.size < 1 || t.size > 3) return false;
        if (r.w != static_cast<int>(strlen(t.text)) * 6 * t.size || r.h != 8 * t.size) return false;
        if (!L::contains(t.box, r) || !L::contains(SCREEN, t.box)) return false;
    }
    return true;
}

static bool textsApart(const Frame& f) {
    for (size_t i = 0; i < f.texts.size(); i++) {
        for (size_t j = i + 1; j < f.texts.size(); j++) {
            if (L::overlaps(L::textRect(f.texts[i]), L::textRect(f.texts[j]))) return false;
        }
    }
    return true;
}

// A text touching the header, the card or a cell stays inside its padding.
static bool textsClearOfEdges(const Frame& f) {
    for (const L::TextItem& t : f.texts) {
        const L::Rect r = L::textRect(t);
        const L::Rect headerIn{L::HEADER_PAD, 0, L::SCREEN_W - 2 * L::HEADER_PAD, L::HEADER_H};
        if (L::overlaps(r, f.layout.header) && !L::contains(headerIn, r)) return false;
        if (f.layout.mode == L::Mode::Printing && L::overlaps(r, f.layout.card) &&
            !L::contains(L::inset(f.layout.card, L::CARD_PAD), r)) {
            return false;
        }
        for (int i = 0; i < f.layout.cellCount; i++) {
            const L::Rect& c = f.layout.cells[i].rect;
            const int pad = f.layout.compact ? 2 : L::CELL_PAD;
            if (L::overlaps(r, c) && !L::contains(L::inset(c, pad), r)) return false;
        }
    }
    return true;
}

static bool textsReadable(const Frame& f, double minRatio) {
    for (const L::TextItem& t : f.texts) {
        if (contrast(t.color, backgroundOf(f, L::textRect(t))) < minRatio) return false;
    }
    return true;
}

static void checkRules(const BambuScreenState& s, const char* name) {
    const Frame f = frameOf(s);
    std::string p(name);
    CHECK(boxesInside(f), (p + ": every box is inside 240x240").c_str());
    CHECK(cellsApart(f), (p + ": cells inside the screen, apart from each other, labels, header and card").c_str());
    CHECK(eachTrayOnce(f, L::trayCount(s)), (p + ": every tray has exactly one cell").c_str());
    CHECK(textsFit(f), (p + ": every text fits its box at its size").c_str());
    CHECK(textsApart(f), (p + ": no two texts overlap").c_str());
    CHECK(textsClearOfEdges(f), (p + ": texts stay off the edges of header, card and cells").c_str());
    CHECK(textsReadable(f, 3.0), (p + ": every text stands out at least 3:1 from what is under it").c_str());
}

// ---- drawing: bands against one whole frame ---------------------------------------

// Paints boxes and each text's extent; enough to see a band shift any of them.
class RasterCanvas {
public:
    RasterCanvas(int height) : height_(height), px_(static_cast<size_t>(L::SCREEN_W) * height, 0) {}
    void fillRect(int x, int y, int w, int h, uint32_t c) {
        for (int yy = y; yy < y + h; yy++) for (int xx = x; xx < x + w; xx++) put(xx, yy, c);
    }
    void drawRect(int x, int y, int w, int h, uint32_t c) {
        fillRect(x, y, w, 1, c);
        fillRect(x, y + h - 1, w, 1, c);
        fillRect(x, y, 1, h, c);
        fillRect(x + w - 1, y, 1, h, c);
    }
    void setTextColor(uint32_t c) { color_ = c; }
    void setTextSize(int s) { size_ = s; }
    void setTextDatum(uint8_t d) { datum_ = d; }
    void drawString(const char* s, int x, int y) {
        const int w = static_cast<int>(strlen(s)) * 6 * size_, h = 8 * size_;
        if (datum_ & 4) y -= h >> 1;
        if (datum_ & 1) x -= w >> 1;
        else if (datum_ & 2) x -= w;
        fillRect(x, y, w, h, color_ ^ 0x5A5A5A);
    }
    uint32_t at(int x, int y) const { return px_[static_cast<size_t>(y) * L::SCREEN_W + x]; }

private:
    int height_;
    std::vector<uint32_t> px_;
    uint32_t color_ = 0;
    int size_ = 1;
    uint8_t datum_ = 0;
    void put(int x, int y, uint32_t c) {
        if (x >= 0 && x < L::SCREEN_W && y >= 0 && y < height_) px_[static_cast<size_t>(y) * L::SCREEN_W + x] = c;
    }
};

static bool bandsMatchWhole(const BambuScreenState& s) {
    RasterCanvas whole(L::SCREEN_H);
    drawBambuScreen(whole, 0, s);
    for (int bandY = 0; bandY < L::SCREEN_H; bandY += 32) {
        RasterCanvas band(32);
        drawBambuScreen(band, bandY, s);
        for (int y = 0; y < 32 && bandY + y < L::SCREEN_H; y++) {
            for (int x = 0; x < L::SCREEN_W; x++) {
                if (band.at(x, y) != whole.at(x, bandY + y)) return false;
            }
        }
    }
    return true;
}

// ---- tests ------------------------------------------------------------------------

static void testOwnerIdle() {
    BambuScreenState s = owner();
    checkRules(s, "owner idle");
    const Frame f = frameOf(s);
    CHECK(f.layout.mode == L::Mode::Grid && hasText(f, "Ready"), "owner idle: the grid under \"Ready\"");
    CHECK(f.layout.labelCount == 2 && hasText(f, "AMS 1") && hasText(f, "AMS 3P"), "owner idle: one label per unit");
    bool ams1OneRow = true;
    for (int i = 1; i < 4; i++) ams1OneRow = ams1OneRow && cellOf(f, i)->rect.y == cellOf(f, 0)->rect.y;
    CHECK(ams1OneRow, "owner idle: the 4-slot AMS sits on one row");
    CHECK(cellOf(f, 4)->rect.y > cellOf(f, 0)->rect.bottom(), "owner idle: the AMS 3P starts below it");
    CHECK(cellOf(f, 0)->rect.w >= 50 && cellOf(f, 0)->rect.h >= 50, "owner idle: cells are at least 50x50");
    CHECK(hasText(f, "640g") && hasText(f, "1000g") && hasText(f, "812g"), "owner idle: linked trays show grams left");
    CHECK(textsIn(f, cellOf(f, 5)->rect).size() == 2, "owner idle: an unlinked tray shows slot and material only");
    const L::TextItem* pla = nullptr;
    for (const L::TextItem* t : textsIn(f, cellOf(f, 6)->rect)) if (!strcmp(t->text, "PLA")) pla = t;
    CHECK(pla && pla->size >= 2, "owner idle: the material is size 2 or more");
}

static void testLinkedAtAGlance() {
    const Frame f = frameOf(owner());
    int strips = 0;
    for (const L::Box& b : f.boxes) strips += b.filled && b.color == L::COLOR_LINK_BG && b.rect.y > L::HEADER_H;
    CHECK(strips == 3, "three linked trays, three dark grams bands");
    const L::Rect band = L::linkStripRect(cellOf(f, 6)->rect);
    CHECK(L::contains(cellOf(f, 6)->rect, band) && hasText(f, "812g") &&
              backgroundOf(f, L::textRect(*findText(f, "812g"))) == L::COLOR_LINK_BG,
          "the grams sit on the band inside the cell");
}

static void testThreePOnly() {
    BambuScreenState s = only3P();
    checkRules(s, "AMS 3P only idle");
    const Frame f = frameOf(s);
    CHECK(f.layout.labelCount == 1 && hasText(f, "AMS 3P"), "AMS 3P only: one label");
    CHECK(cellOf(f, 0)->rect.w >= 50, "AMS 3P only: cells at least 50 wide");
    printFrom(s, 2);
    checkRules(s, "AMS 3P only printing");
    const Frame p = frameOf(s);
    CHECK(p.layout.mode == L::Mode::Printing && hasText(p, "AMS 3P slot 3"), "AMS 3P only printing: the card names the tray");
}

static void testTrayCounts() {
    const int counts[] = {1, 4, 8, 16};
    for (int n : counts) {
        char name[32];
        snprintf(name, sizeof(name), "%d trays", n);
        BambuScreenState s = amsUnits(n);
        checkRules(s, name);
        const Frame f = frameOf(s);
        bool legible = true;
        for (int i = 0; i < f.layout.cellCount; i++) {
            const L::Rect& r = f.layout.cells[i].rect;
            legible = legible && r.w >= L::MIN_CELL_W && r.h >= L::MIN_CELL_H;
            bool material = false;
            for (const L::TextItem* t : textsIn(f, r)) material = material || !strncmp(t->text, s.trays[f.layout.cells[i].tray].type, 3);
            legible = legible && material;
        }
        snprintf(name, sizeof(name), "%d trays: every cell legible", n);
        CHECK(legible, name);
        printFrom(s, n - 1);
        snprintf(name, sizeof(name), "%d trays printing", n);
        checkRules(s, name);
    }
    CHECK(frameOf(amsUnits(4)).layout.cells[0].rect.w > 100, "4 trays: two big columns");
}

static void testExternal() {
    BambuScreenState s = amsUnits(4);
    BambuScreenTray ext = spool(254, 0, "PLA", 0xFF8F00, 730);
    add(s, ext);
    checkRules(s, "AMS and external");
    const Frame f = frameOf(s);
    CHECK(hasText(f, "External"), "external: labelled External");
    bool noSlot = true;
    for (const L::TextItem* t : textsIn(f, cellOf(f, 4)->rect)) noSlot = noSlot && strcmp(t->text, "1") != 0;
    CHECK(noSlot, "external: no slot number, it has one slot");
    char name[24];
    L::trayName(ext, name, sizeof(name));
    CHECK(!strcmp(name, "External"), "external: the tray is just \"External\"");
    s.trays[4].ams = 255;
    L::trayName(s.trays[4], name, sizeof(name));
    CHECK(!strcmp(name, "External"), "unit 255 is External too");
    BambuScreenState only = base();
    add(only, ext);
    printFrom(only, 0);
    checkRules(only, "external only printing");
    const Frame of = frameOf(only);
    CHECK(hasText(of, "External"), "external only printing: the card says External");
    CHECK(hasText(of, "Ext"), "external only printing: the narrow strip label is shortened to Ext");
    const L::Rect chip = of.layout.cells[0].rect;
    const int leftRoom = chip.x - L::CARD_X, rightRoom = L::CARD_X + L::CARD_W - chip.right();
    CHECK(chip.w <= L::MAX_CHIP_W && leftRoom - rightRoom <= 1 && rightRoom - leftRoom <= 1,
          "external only printing: one chip, small and centred under the card");

    // Review of 1d51530: three AMS units and the external spool, printing.
    BambuScreenState full = amsUnits(12);
    add(full, ext);
    printFrom(full, 0);
    checkRules(full, "three AMS and external printing");
    const Frame ff = frameOf(full);
    const L::UnitLabel* extLabel = nullptr;
    for (int i = 0; i < ff.layout.labelCount; i++) {
        if (ff.layout.labels[i].ams == 254) extLabel = &ff.layout.labels[i];
    }
    bool named = false;
    for (const L::TextItem& t : ff.texts) {
        named = named || (extLabel && L::contains(extLabel->box, L::textRect(t)) &&
                          (!strcmp(t.text, "E") || !strcmp(t.text, "Ext") || !strcmp(t.text, "External")));
    }
    CHECK(ff.layout.compact && extLabel && named, "full strip: the external chip still has a label");
}

static void testZeroTrays() {
    BambuScreenState s = base();
    checkRules(s, "zero trays");
    const Frame f = frameOf(s);
    CHECK(f.layout.mode == L::Mode::Message && f.layout.cellCount == 0 && hasText(f, "No trays"), "zero trays: says so");
    s.phase = Phase::Printing;
    s.activeIndex = 0;
    CHECK(frameOf(s).layout.mode == L::Mode::Message, "zero trays: no card even if a tray is claimed active");
}

static void testLongNames() {
    BambuScreenState s = owner();
    snprintf(s.trays[7].type, sizeof(s.trays[7].type), "ABCDEFGHIJKLMNO");
    checkRules(s, "long names idle");
    const Frame f = frameOf(s);
    CHECK(hasText(f, "PETG-CF") && hasText(f, "PLA-AERO"), "long names: PETG-CF and PLA-AERO fit whole");
    bool cut = false;
    for (const L::TextItem* t : textsIn(f, cellOf(f, 7)->rect)) cut = cut || (!strncmp(t->text, "ABCDEF", 6) && strlen(t->text) < 15);
    CHECK(cut, "long names: 15 characters are cut to the cell");
    printFrom(s, 7);
    checkRules(s, "long names printing");
    CHECK(hasText(frameOf(s), "ABCDEFGHIJKLMNO"), "long names: the card has room for 15 characters");

    char out[16];
    L::copyFitted(out, sizeof(out), "PLA-AERO", 4);
    CHECK(!strcmp(out, "PLA"), "a cut never ends on a dash");
    L::copyFitted(out, sizeof(out), "PLA-AERO", 20);
    CHECK(!strcmp(out, "PLA-AERO"), "an uncut name is kept whole");
    CHECK(!L::fitText(out, sizeof(out), "PLA-AERO", 1, 12), "two characters of a long name say too little");
    CHECK(L::fitText(out, sizeof(out), "PLA", 1, 18) && !strcmp(out, "PLA"), "a short name fits whole");
}

static void testWhiteAndBlack() {
    CHECK(L::readableTextColor(0xFFFFFF) == 0x000000, "white filament gets black text");
    CHECK(L::readableTextColor(0x000000) == 0xFFFFFF, "black filament gets white text");
    CHECK(L::readableTextColor(0xFFE100) == 0x000000, "bright yellow gets black text");
    double worst = 99.0;
    for (uint32_t r = 0; r < 256; r += 15)
        for (uint32_t g = 0; g < 256; g += 15)
            for (uint32_t b = 0; b < 256; b += 15) {
                const uint32_t c = (r << 16) | (g << 8) | b;
                const double ratio = contrast(c, L::readableTextColor(c));
                if (ratio < worst) worst = ratio;
            }
    CHECK(worst >= 4.0, "every filament colour gets text at 4:1 or better");

    const Frame f = frameOf(owner());
    bool whiteDrawn = false, blackDrawn = false, blackEdged = false;
    for (const L::Box& b : f.boxes) {
        whiteDrawn = whiteDrawn || (b.filled && b.color == 0xFFFFFF && b.rect.x == cellOf(f, 0)->rect.x);
        blackDrawn = blackDrawn || (b.filled && b.color == 0x000000 && b.rect.y == cellOf(f, 10)->rect.y);
        blackEdged = blackEdged || (!b.filled && b.rect.x == cellOf(f, 10)->rect.x && b.rect.y == cellOf(f, 10)->rect.y &&
                                    contrast(b.color, 0x000000) >= 1.5);
    }
    CHECK(whiteDrawn && blackDrawn, "white and black trays are drawn in their colour");
    CHECK(blackEdged, "a black tray has an edge that shows on the black page");
}

static int activeMarks(const Frame& f) {
    int marks = 0;
    for (const L::Box& b : f.boxes) marks += !b.filled && b.color == L::COLOR_FRAME_OUTER && b.rect.y > L::HEADER_H;
    return marks;
}

static void testActive() {
    BambuScreenState s = owner();
    s.phase = Phase::Preparing;
    s.activeIndex = 6;
    checkRules(s, "preparing with an active tray");
    Frame f = frameOf(s);
    CHECK(f.layout.mode == L::Mode::Grid && hasText(f, "Getting file"), "preparing: the grid under \"Getting file\"");
    bool framed = false;
    for (const L::Box& b : f.boxes) framed = framed || (!b.filled && b.color == L::COLOR_FRAME_OUTER && b.rect.x == cellOf(f, 6)->rect.x);
    CHECK(framed && activeMarks(f) == 2, "preparing: the active tray, and only it, is framed");

    BambuScreenState p = owner();
    printFrom(p, 6);
    checkRules(p, "printing linked");
    f = frameOf(p);
    CHECK(f.layout.mode == L::Mode::Printing && f.layout.compact, "printing: card and strip");
    CHECK(hasText(f, "Printing") && hasText(f, "12/80"), "printing: header says Printing 12/80");
    CHECK(hasText(f, "12/80") && findText(f, "12/80")->size == 2, "printing: layers in size 2");
    uint32_t card = 0;
    for (const L::Box& b : f.boxes) if (b.filled && b.rect.x == f.layout.card.x && b.rect.y == f.layout.card.y) card = b.color;
    CHECK(card == 0xF06292, "printing: the card is the tray's colour");
    CHECK(hasText(f, "PLA") && findText(f, "PLA")->size == 3, "printing: the material in size 3");
    CHECK(hasText(f, "AMS 3P slot 3") && hasText(f, "812 g left") && hasText(f, "12.3 g used") && hasText(f, "christmas"),
          "printing: tray name, grams left, grams used, job");
    bool marked = false;
    for (const L::Box& b : f.boxes) {
        marked = marked || (b.filled && b.color == L::COLOR_FRAME_OUTER && L::overlaps(b.rect, L::activeMarkRect(cellOf(f, 6)->rect)));
    }
    CHECK(marked && activeMarks(f) == 1, "printing: the active chip is framed and underlined");

    BambuScreenState flags = owner();
    flags.trays[2].active = true;
    CHECK(activeMarks(frameOf(flags)) == 2, "a tray flag marks the tray when no index is given");
    flags.activeIndex = 6;
    flags.phase = Phase::Preparing;
    CHECK(L::isActive(flags, 6) && !L::isActive(flags, 2), "the index wins over the flags");
}

static void testUnlinkedAndUnknown() {
    BambuScreenState s = owner();
    printFrom(s, 5);
    checkRules(s, "printing unlinked");
    Frame f = frameOf(s);
    CHECK(hasText(f, "No spool scanned") && !anyTextContains(f, "g left"), "unlinked: says no spool was scanned");

    s.usageKnown = false;
    CHECK(!anyTextContains(frameOf(s), "g used"), "usage not known: no grams used");
    s.trays[5].gramsLeft = 400;
    f = frameOf(s);
    CHECK(hasText(f, "No spool scanned") && !anyTextContains(f, "400"), "unlinked with stale grams: still no number");

    BambuScreenState lk = owner();
    printFrom(lk, 6);
    lk.trays[6].gramsLeft = BambuScreenTray::GRAMS_UNKNOWN;
    f = frameOf(lk);
    CHECK(hasText(f, "Spool linked") && !anyTextContains(f, "g left"), "linked, grams unknown: no number");
    lk.phase = Phase::Idle;
    lk.activeIndex = BambuScreenState::NO_TRAY;
    f = frameOf(lk);
    bool number = false;
    for (const L::TextItem* t : textsIn(f, L::linkStripRect(cellOf(f, 6)->rect))) number = number || strchr(t->text, 'g');
    CHECK(!number && hasText(f, "linked"), "grid, grams unknown: the band says linked, no number");

    BambuScreenState u = owner();
    f = frameOf(u);
    bool grey = false;
    for (const L::Box& b : f.boxes) grey = grey || (b.filled && b.color == L::COLOR_UNKNOWN_BG && b.rect.x == cellOf(f, 4)->rect.x);
    bool question = false;
    for (const L::TextItem* t : textsIn(f, cellOf(f, 4)->rect)) question = question || !strcmp(t->text, "?");
    CHECK(grey && question, "present but not described: grey with ?");
    printFrom(u, 4);
    checkRules(u, "printing an unknown tray");
    CHECK(hasText(frameOf(u), "Unknown"), "present but not described: the card says Unknown");
}

static void testEmptySlot() {
    BambuScreenState s = owner();
    s.trays[3].linked = true;
    s.trays[3].gramsLeft = 500;
    const Frame f = frameOf(s);
    bool dark = false;
    for (const L::Box& b : f.boxes) dark = dark || (b.filled && b.color == L::COLOR_EMPTY_BG && b.rect.x == cellOf(f, 3)->rect.x);
    bool words = false, grams = false;
    for (const L::TextItem* t : textsIn(f, cellOf(f, 3)->rect)) {
        words = words || !strcmp(t->text, "Empty");
        grams = grams || strchr(t->text, 'g');
    }
    CHECK(dark && words && !grams, "empty slot: dark, says Empty, no grams even with a stale link");
    bool dim = textsIn(f, cellOf(f, 3)->rect).size() == 2;
    for (const L::TextItem* t : textsIn(f, cellOf(f, 3)->rect)) dim = dim && t->color == L::COLOR_EMPTY_TEXT;
    CHECK(dim, "empty slot: slot number and word are dimmed, not filament ink");
    std::vector<L::TextItem> narrow;
    L::emitEmpty([&](const L::TextItem& t) { narrow.push_back(t); }, L::Rect{0, 40, 20, 16}, 2);
    CHECK(narrow.size() == 1 && !strcmp(narrow[0].text, "-"), "empty slot too narrow for the word: a dash, never a stub");
    BambuScreenState p = owner();
    printFrom(p, 6);
    const Frame pf = frameOf(p);
    CHECK(textsIn(pf, cellOf(pf, 3)->rect).size() == 1, "empty chip: only its slot number, never a cut word");
    BambuScreenState wide = only3P();
    wide.trays[4] = emptySlot(33, 4);
    printFrom(wide, 2);
    const Frame wf = frameOf(wide);
    CHECK(cellOf(wf, 4)->rect.w >= 28 && textsIn(wf, cellOf(wf, 4)->rect).size() == 1,
          "empty chip with room for a word: still only its slot number");
}

static void testHeader() {
    BambuScreenState s = owner();
    s.phase = Phase::Offline;
    checkRules(s, "offline");
    Frame f = frameOf(s);
    CHECK(f.layout.mode == L::Mode::Message && hasText(f, "Printer offline"), "offline: says so, no stale trays");
    CHECK(hasText(f, "Waiting for") && hasText(f, "the printer") && findText(f, "the printer")->size == 2,
          "offline: the body says it is waiting for the printer, in size 2");
    s.staged = true;
    f = frameOf(s);
    CHECK(hasText(f, "Printer offline") && L::headerFill(s) == L::COLOR_HEADER_BG, "offline wins over a staged spool");

    BambuScreenState st = owner();
    st.staged = true;
    checkRules(st, "staged");
    f = frameOf(st);
    CHECK(hasText(f, "Put spool in a tray") && findText(f, "Put spool in a tray")->size == 2 &&
          L::headerFill(st) == L::COLOR_STAGED_BG, "staged: tells what to do, in size 2, on amber");
    printFrom(st, 6);
    st.staged = true;
    checkRules(st, "printing and staged");
    f = frameOf(st);
    CHECK(hasText(f, "Put spool in a tray") && !hasText(f, "12/80"), "printing and staged: the instruction wins");

    BambuScreenState ph = owner();
    ph.phase = Phase::Finished;
    CHECK(hasText(frameOf(ph), "Finished"), "finished: says so");
    ph.phase = Phase::Stopped;
    checkRules(ph, "stopped");
    CHECK(hasText(frameOf(ph), "Stopped") && !hasText(frameOf(ph), "Finished"), "stopped: says stopped, not finished");
    ph.phase = Phase::Preparing;
    CHECK(hasText(frameOf(ph), "Getting file"), "preparing: says getting file");
    printFrom(ph, 6);
    ph.layer = 0;
    f = frameOf(ph);
    CHECK(hasText(f, "Printing") && !anyTextContains(f, "/"), "layer not known: no layer count");
    ph.layer = 123456;
    ph.totalLayers = 999999;
    f = frameOf(ph);
    checkRules(ph, "huge layer numbers");
    CHECK(!anyTextContains(f, "123456"), "layers too long for the header are left out");
}

static void testOddInput() {
    BambuScreenState s = amsUnits(16);
    s.trayCount = 200;
    checkRules(s, "tray count over the limit");
    BambuScreenState a = owner();
    a.phase = Phase::Printing;
    a.activeIndex = 11;
    CHECK(frameOf(a).layout.mode == L::Mode::Grid, "active index past the trays: no card");
    BambuScreenState many = base();
    for (int i = 0; i < 16; i++) add(many, spool(static_cast<uint8_t>(100 + i), 0, "PLA", 0x808080 + i));
    checkRules(many, "16 units of one");
    printFrom(many, 15);
    checkRules(many, "16 units of one printing");
}

static void testWords() {
    char out[24];
    CHECK(L::gramsText(812, out, sizeof(out), 6) && !strcmp(out, "812g"), "812 grams: 812g");
    CHECK(L::gramsText(1250, out, sizeof(out), 4) && !strcmp(out, "1.2k"), "1250 grams in 4 characters: 1.2k");
    CHECK(L::gramsText(12500, out, sizeof(out), 3) && !strcmp(out, "12k"), "12500 grams in 3 characters: 12k");
    CHECK(!L::gramsText(BambuScreenTray::GRAMS_UNKNOWN, out, sizeof(out), 8), "unknown grams: no number");
    CHECK(L::gramsText(1250, out, sizeof(out), 2) && !strcmp(out, "1k"), "1250 grams in 2 characters: 1k");
    CHECK(!L::gramsText(1250, out, sizeof(out), 1), "no room: no number");
    L::unitName(0, out, sizeof(out));
    CHECK(!strcmp(out, "AMS 1"), "unit 0 is AMS 1");
    L::unitName(3, out, sizeof(out));
    CHECK(!strcmp(out, "AMS 4"), "unit 3 is AMS 4");
    L::unitName(33, out, sizeof(out));
    CHECK(!strcmp(out, "AMS 3P"), "unit 33 is AMS 3P");
    L::unitShortName(33, out, sizeof(out));
    CHECK(!strcmp(out, "3P"), "unit 33 short is 3P");
}

static void testBands() {
    std::vector<BambuScreenState> states;
    states.push_back(owner());
    BambuScreenState p = owner();
    printFrom(p, 6);
    states.push_back(p);
    states.push_back(amsUnits(16));
    BambuScreenState off = owner();
    off.phase = Phase::Offline;
    states.push_back(off);
    BambuScreenState staged = only3P();
    staged.staged = true;
    states.push_back(staged);
    bool same = true;
    for (const BambuScreenState& s : states) same = same && bandsMatchWhole(s);
    CHECK(same, "drawn in 32-row bands, the screen equals the one drawn whole");
}


// ---- trays whose spool disagrees with the printer ------------------------------------

static bool expectFlag(const BambuScreenTray& t) {
    return t.present && t.linked && (t.materialMismatch || t.colorMismatch);
}

static int flagBoxesIn(const Frame& f, const L::Rect& r) {
    int n = 0;
    for (const L::Box& b : f.boxes) n += b.filled && b.color == L::COLOR_FLAG_BG && L::contains(r, b.rect);
    return n;
}

static bool bangIn(const Frame& f, const L::Rect& r) {
    for (const L::TextItem* t : textsIn(f, r)) {
        if (!strcmp(t->text, "!") && t->color == L::COLOR_FLAG_INK) return true;
    }
    return false;
}

// The "!" mark sits on exactly the trays that are flagged, as a box and a symbol.
static bool marksExactly(const Frame& f, const BambuScreenState& s) {
    for (int i = 0; i < f.layout.cellCount; i++) {
        const L::Cell& c = f.layout.cells[i];
        const bool marked = flagBoxesIn(f, c.rect) == 1 && bangIn(f, c.rect);
        const bool clean = flagBoxesIn(f, c.rect) == 0 && !bangIn(f, c.rect);
        if (expectFlag(s.trays[c.tray]) ? !marked : !clean) return false;
    }
    return true;
}

// A flag box stays inside its cell or card, clear of every other text and of the grams band.
static bool flagsClear(const Frame& f) {
    for (const L::Box& b : f.boxes) {
        if (!b.filled || b.color != L::COLOR_FLAG_BG || b.rect.y < L::HEADER_H) continue;
        for (const L::TextItem& t : f.texts) {
            if (t.text[0] != '!' && L::overlaps(L::textRect(t), b.rect)) return false;
        }
        bool home = f.layout.mode == L::Mode::Printing && L::contains(L::inset(f.layout.card, L::CARD_PAD), b.rect);
        for (int i = 0; i < f.layout.cellCount; i++) {
            const L::Rect& c = f.layout.cells[i].rect;
            if (!L::overlaps(c, b.rect)) continue;
            if (!L::contains(L::inset(c, 1), b.rect)) return false;
            if (!f.layout.compact && L::overlaps(L::linkStripRect(c), b.rect)) return false;
            home = true;
        }
        if (!home) return false;
    }
    return true;
}

static void checkFlagRules(const BambuScreenState& s, const char* name) {
    checkRules(s, name);
    const Frame f = frameOf(s);
    std::string p(name);
    CHECK(marksExactly(f, s), (p + ": a ! mark on every flagged tray and on no other").c_str());
    CHECK(flagsClear(f), (p + ": marks stay in their cell, off texts and the grams band").c_str());
    CHECK(bandsMatchWhole(s), (p + ": drawn in bands equals drawn whole").c_str());
}

static void testFlagsIdle() {
    BambuScreenState s = ownerMaterialFlag();
    checkFlagRules(s, "material flag idle");
    Frame f = frameOf(s);
    CHECK(hasText(f, "! Check 1 tray") && findText(f, "! Check 1 tray")->size == 2, "material flag: header asks to check 1 tray");
    CHECK(hasText(f, "! Check 1 tray") && findText(f, "! Check 1 tray")->color == L::COLOR_FLAG_TEXT,
          "material flag: header words in amber");
    bool printerMaterial = false;
    for (const L::TextItem* t : textsIn(f, cellOf(f, 2)->rect)) printerMaterial = printerMaterial || !strcmp(t->text, "PETG");
    CHECK(printerMaterial && !anyTextContains(f, "PC-ABS"), "material flag: the cell keeps the printer's material");
    const L::TextItem* bang = nullptr;
    for (const L::TextItem* t : textsIn(f, cellOf(f, 2)->rect)) if (!strcmp(t->text, "!")) bang = t;
    CHECK(bang && bang->size == 2, "material flag: the mark is as big as the slot number");

    BambuScreenState c = owner();
    flagColor(c.trays[6]);
    checkFlagRules(c, "colour flag idle");
    flagMaterial(c.trays[2], "PC-ABS");
    flagColor(c.trays[2]);
    checkFlagRules(c, "both flags idle");
    CHECK(hasText(frameOf(c), "! Check 2 trays"), "two flagged trays: header asks to check 2 trays");

    BambuScreenState d = owner();
    flagColor(d.trays[0]);
    d.trays[0] = spool(0, 0, "PLA", 0xFFFFFF, 640);
    d.trays[0].colorMismatch = true;
    d.trays[5].materialMismatch = true;
    d.trays[3].linked = true;
    d.trays[3].colorMismatch = true;
    d.trays[3].materialMismatch = true;
    f = frameOf(d);
    CHECK(L::flaggedCount(d) == 1 && hasText(f, "! Check 1 tray"), "flags on an unlinked or empty tray are ignored");
    checkFlagRules(d, "stray flags");
}

static void testFlagHeaderPriority() {
    BambuScreenState s = ownerMaterialFlag();
    s.staged = true;
    CHECK(hasText(frameOf(s), "Put spool in a tray"), "staged wins over trays to check");
    s.staged = false;
    s.phase = Phase::Offline;
    CHECK(hasText(frameOf(s), "Printer offline"), "offline wins over trays to check");
    s.phase = Phase::Finished;
    CHECK(hasText(frameOf(s), "Finished") && !anyTextContains(frameOf(s), "Check"), "finished keeps its word");
    s.phase = Phase::Preparing;
    checkFlagRules(s, "flag while preparing");
    CHECK(hasText(frameOf(s), "Getting file"), "preparing keeps its word, the mark stays in the grid");
    s.phase = Phase::Printing;
    checkFlagRules(s, "flag while printing with no active tray");
    CHECK(hasText(frameOf(s), "Printing"), "printing keeps its word");
}

static const L::TextItem* cardFlagLine(const Frame& f) {
    for (const L::TextItem& t : f.texts) {
        if (!strncmp(t.text, "! Spool", 7)) return &t;
    }
    return nullptr;
}

static void testFlagCard() {
    BambuScreenState s = ownerMaterialFlag();
    printFrom(s, 2);
    checkFlagRules(s, "material flag printing");
    Frame f = frameOf(s);
    const L::TextItem* line = cardFlagLine(f);
    CHECK(line && !strcmp(line->text, "! Spool: PC-ABS") && line->size == 2, "card: ! Spool: PC-ABS in size 2");
    CHECK(line && backgroundOf(f, L::textRect(*line)) == L::COLOR_FLAG_BG, "card: the words sit on the amber band");
    CHECK(hasText(f, "PETG") && findText(f, "PETG")->size == 3, "card: the material is still the printer's, size 3");
    CHECK(hasText(f, "1000 g left") && hasText(f, "12.3 g used") && !hasText(f, "christmas"),
          "card: the job name gives way first, grams left and used stay");

    BambuScreenState c = owner();
    flagColor(c.trays[6]);
    printFrom(c, 6);
    checkFlagRules(c, "colour flag printing");
    f = frameOf(c);
    line = cardFlagLine(f);
    CHECK(line && !strcmp(line->text, "! Spool colour differs"), "card: ! Spool colour differs");

    flagMaterial(c.trays[6], "PC-ABS");
    checkFlagRules(c, "both flags printing");
    f = frameOf(c);
    line = cardFlagLine(f);
    CHECK(line && !strcmp(line->text, "! Spool: PC-ABS, other colour"), "card: ! Spool: PC-ABS, other colour");
    CHECK(hasText(f, "812 g left"), "card: grams left kept with both flags");

    flagMaterial(c.trays[6], "TPU-95A-HF-LONG");
    checkFlagRules(c, "both flags, long spool name");
    f = frameOf(c);
    line = cardFlagLine(f);
    CHECK(line && !strcmp(line->text, "! Spool: TPU-95A-HF-LONG, colour"), "card: a long name shortens the colour words");

    c.trays[6].spoolType[0] = '\0';
    f = frameOf(c);
    line = cardFlagLine(f);
    CHECK(line && !strcmp(line->text, "! Spool type and colour differ"), "card: no spool name, words without it");
    c.trays[6].colorMismatch = false;
    f = frameOf(c);
    line = cardFlagLine(f);
    CHECK(line && !strcmp(line->text, "! Spool type differs"), "card: no spool name, type only");

    BambuScreenState u = owner();
    u.trays[5].materialMismatch = true;
    printFrom(u, 5);
    CHECK(cardFlagLine(frameOf(u)) == nullptr, "card: a flag on an unlinked tray is ignored");

    BambuScreenState tall = ownerMaterialFlag();
    printFrom(tall, 2);
    const L::CardPlan small = L::cardPlan(tall, L::Rect{6, 36, 228, 112});
    CHECK(!small.shown[L::CARD_JOB] && !small.shown[L::CARD_USED] && small.shown[L::CARD_GRAMS] && small.shown[L::CARD_FLAG],
          "card: with less room the grams used go next, the grams left stay");
    const L::CardPlan roomy = L::cardPlan(tall, L::Rect{6, 36, 228, 200});
    CHECK(roomy.shown[L::CARD_JOB] && roomy.shown[L::CARD_USED], "card: with room nothing is dropped");
    bool ordered = true;
    int lastBottom = 0;
    for (int i = 0; i < L::CARD_LINES; i++) {
        if (!small.shown[i]) continue;
        ordered = ordered && small.line[i].y >= lastBottom && small.line[i].bottom() <= 36 + 112;
        lastBottom = small.line[i].bottom();
    }
    CHECK(ordered, "card: lines in order, apart, inside the card");

    BambuScreenState sparse = owner();
    printFrom(sparse, 6);
    sparse.job[0] = '\0';
    sparse.usageKnown = false;
    const L::Rect card{L::CARD_X, L::CARD_Y, L::CARD_W, L::CARD_H};
    const L::CardPlan few = L::cardPlan(sparse, card);
    int first = -1, last = -1, prevBottom = -1;
    bool tight = true;
    for (int i = 0; i < L::CARD_LINES; i++) {
        if (!few.shown[i]) continue;
        if (first < 0) first = i;
        if (prevBottom >= 0) tight = tight && few.line[i].y - prevBottom <= L::CARD_MAX_GAP;
        prevBottom = few.line[i].bottom();
        last = i;
    }
    CHECK(tight, "card: few lines stay together, no gap over the maximum");
    const int above = few.line[first].y - card.y, below = card.bottom() - few.line[last].bottom();
    CHECK(above - below <= 1 && below - above <= 1, "card: the lines are centred in the card");

    CHECK(L::gridFlagRect(L::Rect{0, 40, 20, 40}).w == 0, "a grid cell too narrow for the mark next to its number has none");
    CHECK(L::gridFlagRect(L::Rect{0, 40, 30, 40}).w > 0, "a 30 pixel cell has room for the mark");
}

static void testFlagsMany() {
    BambuScreenState s = amsUnits(16);
    flagMaterial(s.trays[0], "PETG-HF");
    flagColor(s.trays[6]);
    flagMaterial(s.trays[12], "ABS");
    flagColor(s.trays[12]);
    checkFlagRules(s, "16 trays, three flags");
    Frame f = frameOf(s);
    CHECK(hasText(f, "! Check 3 trays"), "16 trays: header asks to check 3 trays");
    bool whole = false;
    for (const L::TextItem* t : textsIn(f, cellOf(f, 6)->rect)) whole = whole || !strcmp(t->text, "PETG");
    CHECK(whole, "16 trays: a flagged PETG-CF shortens to PETG, never PETG-C");
    printFrom(s, 12);
    checkFlagRules(s, "16 trays, three flags, printing");
    f = frameOf(s);
    int chips = 0;
    for (int i = 0; i < f.layout.cellCount; i++) chips += flagBoxesIn(f, f.layout.cells[i].rect);
    CHECK(chips == 3, "16 trays printing: three flagged chips");

    BambuScreenState p = only3P();
    flagMaterial(p.trays[0], "PC-ABS");
    flagColor(p.trays[5]);
    printFrom(p, 5);
    p.job[0] = '\0';
    checkFlagRules(p, "AMS 3P printing with flags, no job");
    f = frameOf(p);
    bool material = false;
    for (const L::TextItem* t : textsIn(f, cellOf(f, 0)->rect)) material = material || !strcmp(t->text, "PLA");
    CHECK(material, "a wide flagged chip keeps its material above the mark");

    BambuScreenState narrow = base();
    for (int i = 0; i < 16; i++) add(narrow, spool(static_cast<uint8_t>(100 + i), 0, "PLA", 0x808080 + i, 100));
    for (int i = 0; i < 16; i++) flagColor(narrow.trays[i]);
    checkRules(narrow, "16 single units all flagged");
    printFrom(narrow, 3);
    checkRules(narrow, "16 single units all flagged, printing");
    CHECK(flagsClear(frameOf(narrow)), "chips too narrow for a mark stay clean, the card still says it");
}

static void testNameCuts() {
    char out[16];
    L::copyFitted(out, sizeof(out), "PETG-CF", 6);
    CHECK(!strcmp(out, "PETG"), "a cut inside a word goes back to the separator");
    L::copyFitted(out, sizeof(out), "PLA Silk+", 7);
    CHECK(!strcmp(out, "PLA"), "a cut inside the second word keeps the first");
    L::copyFitted(out, sizeof(out), "ABCDEFGHIJKLMNO", 6);
    CHECK(!strcmp(out, "ABCDEF"), "one long word is cut where it must be");
    L::copyFitted(out, sizeof(out), "PETG-CF", 5);
    CHECK(!strcmp(out, "PETG"), "a cut right after the separator drops it");
}

// More trays reported than fit: the active tray first, then the linked ones,
// then the rest, each in report order.
static void testTrayChoice() {
    uint8_t rank[20];
    uint8_t keep[20];
    for (int i = 0; i < 16; i++) rank[i] = L::trayRank(false, true);
    rank[16] = L::trayRank(true, false);
    rank[17] = L::trayRank(false, false);
    size_t kept = L::keepTrays(rank, 18, 16, keep);
    bool linkedKept = true;
    for (int i = 1; i < 16; i++) linkedKept = linkedKept && keep[i] == i - 1;
    CHECK(kept == 16 && keep[0] == 16, "16 linked trays before an unlinked active one: the active one is kept");
    CHECK(linkedKept, "then the linked trays in report order, the last one left out");

    rank[0] = L::trayRank(false, false);
    rank[1] = L::trayRank(false, true);
    rank[2] = L::trayRank(true, true);
    rank[3] = L::trayRank(false, false);
    kept = L::keepTrays(rank, 4, 3, keep);
    CHECK(kept == 3 && keep[0] == 2 && keep[1] == 1 && keep[2] == 0, "active, linked, then the rest");
    kept = L::keepTrays(rank, 4, 16, keep);
    CHECK(kept == 4 && keep[3] == 3, "with room enough every tray is kept");
    CHECK(L::keepTrays(rank, 0, 16, keep) == 0 && L::keepTrays(rank, 4, 0, keep) == 0, "no trays or no room: none kept");
}

// Trays left out are counted in the header as "+N".
static void testOmittedMarker() {
    BambuScreenState s = amsUnits(16);
    s.traysOmitted = 3;
    checkRules(s, "trays left out, idle");
    Frame f = frameOf(s);
    const L::TextItem* more = findText(f, "+3");
    CHECK(more && L::contains(f.layout.header, L::textRect(*more)) && hasText(f, "Ready"),
          "idle: the header says Ready and +3");

    printFrom(s, 5);
    checkRules(s, "trays left out, printing");
    f = frameOf(s);
    CHECK(hasText(f, "+3") && hasText(f, "Printing") && hasText(f, "12/80"), "printing: +3 beside the layer count");

    s.staged = true;
    checkRules(s, "trays left out, staged");
    f = frameOf(s);
    CHECK(!hasText(f, "+3") && findText(f, "Put spool in a tray") && findText(f, "Put spool in a tray")->size == 2,
          "staged: the instruction keeps the whole header");

    BambuScreenState none = amsUnits(16);
    CHECK(!anyTextContains(frameOf(none), "+"), "nothing left out: no marker");
}

int main() {
    printf("=== Bambu screen layout ===\n");
    testOwnerIdle();
    testLinkedAtAGlance();
    testThreePOnly();
    testTrayCounts();
    testExternal();
    testZeroTrays();
    testLongNames();
    testWhiteAndBlack();
    testActive();
    testUnlinkedAndUnknown();
    testEmptySlot();
    testHeader();
    testOddInput();
    testWords();
    testBands();
    testFlagsIdle();
    testFlagHeaderPriority();
    testFlagCard();
    testFlagsMany();
    testNameCuts();
    testTrayChoice();
    testOmittedMarker();
    printf("%s: %d failure(s)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
