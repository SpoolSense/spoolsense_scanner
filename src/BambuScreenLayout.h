#ifndef BAMBU_SCREEN_LAYOUT_H
#define BAMBU_SCREEN_LAYOUT_H

// BambuScreenLayout: geometry and wording of the Bambu direct mode screen
// (issue #389). Every decision lives here: the screen mode, the header, the
// "printing" card, where each tray cell goes, what every text says, at which
// size and in which colour. BambuScreen.h only walks the boxes and texts this
// header hands out, so the rules are checked natively without a display.
//
// The text model is the display's built-in font: 6x8 pixels per character at
// size 1, scaled by the size. A text is always given with the box it has to
// fit in; textRect() says where it really lands.
//
// Pure logic: no Arduino, no display library, no heap.

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "BambuScreenTypes.h"

namespace BambuScreenLayout {

constexpr int SCREEN_W = 240;
constexpr int SCREEN_H = 240;
constexpr int GLYPH_W = 6;
constexpr int GLYPH_H = 8;

constexpr int HEADER_H = 32;
constexpr int HEADER_PAD = 6;
constexpr int CELL_GAP = 3;
constexpr int UNIT_GAP = 5;
constexpr int LABEL_H = 10;
constexpr int CELL_PAD = 3;     // edge and active frame, kept clear of text
constexpr int MIN_CELL_W = 28;
constexpr int MIN_CELL_H = 30;
constexpr int MAX_ASPECT_X10 = 24;  // neither side more than 2.4x the other
constexpr int MIN_TEXT_CHARS = 3;   // a material cut shorter than this is left out

constexpr int GRID_X = 4;
constexpr int GRID_Y = HEADER_H + 3;
constexpr int GRID_W = SCREEN_W - 2 * GRID_X;
constexpr int GRID_H = SCREEN_H - GRID_Y - 3;

constexpr int CARD_X = 6;
constexpr int CARD_Y = HEADER_H + 4;
constexpr int CARD_W = SCREEN_W - 2 * CARD_X;
constexpr int CARD_H = 146;
constexpr int CARD_PAD = 6;
constexpr int CARD_VPAD = 6;
constexpr int CARD_MIN_GAP = 5;
constexpr int CARD_MAX_GAP = 10;
constexpr int STRIP_LABEL_Y = CARD_Y + CARD_H + 5;
constexpr int CHIP_Y = STRIP_LABEL_Y + LABEL_H + 1;
constexpr int ACTIVE_MARK_H = 3;  // bar under the active chip
constexpr int CHIP_H = SCREEN_H - 2 - ACTIVE_MARK_H - 1 - CHIP_Y;
constexpr int CHIP_GAP = 2;
constexpr int MAX_CHIP_W = 40;

// Same family as TFTManager's screens: black page, navy header, cyan accent.
constexpr uint32_t COLOR_HEADER_BG = 0x1A1A2E;
constexpr uint32_t COLOR_TEXT = 0xFFFFFF;
constexpr uint32_t COLOR_INK_DARK = 0x000000;
constexpr uint32_t COLOR_SUBTEXT = 0xAAAAAA;
constexpr uint32_t COLOR_ACCENT = 0x4FC3F7;
constexpr uint32_t COLOR_OK = 0x00CC66;
constexpr uint32_t COLOR_ALERT = 0xFF4444;
constexpr uint32_t COLOR_STAGED_BG = 0xFFB300;
constexpr uint32_t COLOR_CELL_EDGE = 0x4A4A4A;
constexpr uint32_t COLOR_EMPTY_BG = 0x121212;
constexpr uint32_t COLOR_EMPTY_EDGE = 0x303030;
constexpr uint32_t COLOR_EMPTY_TEXT = 0x6A6A6A;
constexpr uint32_t COLOR_UNKNOWN_BG = 0x707070;
constexpr uint32_t COLOR_LINK_BG = COLOR_HEADER_BG;
constexpr uint32_t COLOR_FRAME_OUTER = 0xFFFFFF;
constexpr uint32_t COLOR_FRAME_INNER = 0x000000;
// A tray whose spool disagrees with the printer: a black "!" on amber with a
// black edge, so the mark is a shape and a symbol, never a colour alone.
constexpr uint32_t COLOR_FLAG_BG = 0xFFB300;
constexpr uint32_t COLOR_FLAG_INK = 0x000000;
constexpr uint32_t COLOR_FLAG_TEXT = 0xFFB300;  // the header's count, on navy

constexpr size_t MAX_TRAYS = BambuScreenState::MAX_TRAYS;

struct Rect {
    int x, y, w, h;
    int right() const { return x + w; }
    int bottom() const { return y + h; }
};

enum class Mode : uint8_t {
    Message,   // offline, or no trays: a short sentence instead of trays
    Grid,      // every tray, as large as the screen allows
    Printing,  // the active tray as a card, every tray as a strip below it
};

enum class Anchor : uint8_t { TopLeft, MiddleLeft, MiddleCenter, MiddleRight };

struct Box {
    Rect rect;
    uint32_t color;
    bool filled;  // false: a one pixel outline
};

struct TextItem {
    static constexpr size_t TEXT_MAX = 40;
    char text[TEXT_MAX];
    Rect box;  // the text must stay inside it
    Anchor anchor;
    uint8_t size;
    uint32_t color;
};

struct Cell {
    Rect rect;
    uint8_t tray;  // index into BambuScreenState::trays
};

struct UnitLabel {
    Rect box;
    uint8_t ams;
};

struct Layout {
    Mode mode;
    bool compact;  // the cells are the strip under the printing card
    Rect header;
    Rect card;     // Printing only
    uint8_t cellCount;
    Cell cells[MAX_TRAYS];
    uint8_t labelCount;
    UnitLabel labels[MAX_TRAYS];
};

// ---- small helpers --------------------------------------------------------

inline Rect inset(const Rect& r, int d) { return {r.x + d, r.y + d, r.w - 2 * d, r.h - 2 * d}; }

inline bool contains(const Rect& outer, const Rect& inner) {
    return inner.x >= outer.x && inner.y >= outer.y &&
           inner.right() <= outer.right() && inner.bottom() <= outer.bottom();
}

inline bool overlaps(const Rect& a, const Rect& b) {
    return a.x < b.right() && b.x < a.right() && a.y < b.bottom() && b.y < a.bottom();
}

inline int textWidth(const char* s, int size) { return static_cast<int>(strlen(s)) * GLYPH_W * size; }
inline int textHeight(int size) { return GLYPH_H * size; }

inline bool textFits(const char* s, int size, int w, int h) {
    return size > 0 && textWidth(s, size) <= w && textHeight(size) <= h;
}

// The point handed to the display, given the anchor, inside the box.
inline void anchorPoint(const TextItem& t, int& x, int& y) {
    const Rect& b = t.box;
    x = b.x;
    y = b.y;
    if (t.anchor == Anchor::TopLeft) return;
    y = b.y + b.h / 2;
    if (t.anchor == Anchor::MiddleCenter) x = b.x + b.w / 2;
    if (t.anchor == Anchor::MiddleRight) x = b.right();
}

// Where the text really lands: the display's datum arithmetic (halves round down).
inline Rect textRect(const TextItem& t) {
    int x, y;
    anchorPoint(t, x, y);
    const int w = textWidth(t.text, t.size);
    const int h = textHeight(t.size);
    if (t.anchor == Anchor::MiddleCenter) x -= w >> 1;
    if (t.anchor == Anchor::MiddleRight) x -= w;
    if (t.anchor != Anchor::TopLeft) y -= h >> 1;
    return {x, y, w, h};
}

inline int trayCount(const BambuScreenState& s) {
    return s.trayCount < MAX_TRAYS ? s.trayCount : static_cast<int>(MAX_TRAYS);
}

inline int activeIndex(const BambuScreenState& s) {
    return (s.activeIndex >= 0 && s.activeIndex < trayCount(s)) ? s.activeIndex : BambuScreenState::NO_TRAY;
}

// activeIndex is the printer's own word; the tray flags only count without it.
inline bool isActive(const BambuScreenState& s, int i) {
    return s.activeIndex == BambuScreenState::NO_TRAY ? s.trays[i].active : i == activeIndex(s);
}

inline Mode modeFor(const BambuScreenState& s) {
    if (s.phase == BambuScreenState::Phase::Offline || trayCount(s) == 0) return Mode::Message;
    if (s.phase == BambuScreenState::Phase::Printing && activeIndex(s) >= 0) return Mode::Printing;
    return Mode::Grid;
}

// ---- which trays make the list ------------------------------------------------

// When the printer reports more trays than fit, the active tray is kept
// first, then the linked ones, then the rest, each group in report order.
constexpr uint8_t TRAY_RANKS = 3;
inline uint8_t trayRank(bool active, bool linked) { return active ? 0 : linked ? 1 : 2; }

// rank[i] is trayRank() of reported tray i. keep gets the indices of the trays
// kept, at most capacity, and the count of them is returned.
inline size_t keepTrays(const uint8_t* rank, size_t count, size_t capacity, uint8_t* keep) {
    size_t kept = 0;
    for (uint8_t r = 0; r < TRAY_RANKS; r++) {
        for (size_t i = 0; i < count && kept < capacity; i++) {
            if (rank[i] == r) keep[kept++] = static_cast<uint8_t>(i);
        }
    }
    return kept;
}

// ---- colours ---------------------------------------------------------------

inline uint32_t rgb(uint8_t r, uint8_t g, uint8_t b) {
    return (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | b;
}

// Black or white, whichever stands out more. Light is weighed as the eye
// does (relative luminance, gamma taken as 2), which plain luma gets wrong on
// greens; every colour then keeps at least 4.2:1. White and black filament
// are real colours and get the same rule.
inline uint32_t readableTextColor(uint32_t bg) {
    const uint32_t r = (bg >> 16) & 0xFF, g = (bg >> 8) & 0xFF, b = bg & 0xFF;
    const uint32_t light = 2126 * r * r + 7152 * g * g + 722 * b * b;  // luminance x 10000 x 255^2
    return light > 1950u * 65025u ? COLOR_INK_DARK : COLOR_TEXT;
}

inline uint32_t trayFill(const BambuScreenTray& t) {
    if (!t.present) return COLOR_EMPTY_BG;
    if (t.hasColor) return rgb(t.color[0], t.color[1], t.color[2]);
    return COLOR_UNKNOWN_BG;
}

inline uint32_t trayInk(const BambuScreenTray& t) {
    return t.present ? readableTextColor(trayFill(t)) : COLOR_EMPTY_TEXT;
}

inline bool hasLinkStrip(const BambuScreenTray& t) { return t.present && t.linked; }

// A disagreement only counts on a tray that holds a linked spool.
inline bool isFlagged(const BambuScreenTray& t) {
    return t.present && t.linked && (t.materialMismatch || t.colorMismatch);
}

inline int flaggedCount(const BambuScreenState& s) {
    int n = 0;
    for (int i = 0; i < trayCount(s); i++) n += isFlagged(s.trays[i]);
    return n;
}

// ---- words -----------------------------------------------------------------

inline bool isNameSeparator(char c) { return c == '-' || c == ' ' || c == '_' || c == '.' || c == '+' || c == '/'; }

// Copies at most maxChars of `in`. A cut inside a word goes back to the last
// separator before it ("PETG-CF" never becomes "PETG-C"), and never ends on one.
inline void copyFitted(char* out, size_t outSize, const char* in, int maxChars) {
    if (outSize == 0) return;
    size_t n = strlen(in);
    if (maxChars < 0) maxChars = 0;
    if (n > static_cast<size_t>(maxChars)) {
        n = static_cast<size_t>(maxChars);
        if (!isNameSeparator(in[n])) {
            size_t k = n;
            while (k > 0 && !isNameSeparator(in[k - 1])) k--;
            if (k > 1) n = k;
        }
        while (n > 0 && isNameSeparator(in[n - 1])) n--;
    }
    if (n >= outSize) n = outSize - 1;
    memcpy(out, in, n);
    out[n] = '\0';
}

// `in` at `size`, cut to `width`; false when what is left says too little.
inline bool fitText(char* out, size_t outSize, const char* in, int size, int width) {
    copyFitted(out, outSize, in, width / (GLYPH_W * size));
    const size_t whole = strlen(in);
    const size_t kept = strlen(out);
    if (kept == 0) return false;
    return kept == whole || kept >= MIN_TEXT_CHARS;
}

inline bool isExternal(uint8_t ams) { return ams == 254 || ams == 255; }

inline void unitName(uint8_t ams, char* out, size_t n) {
    if (ams <= 3) snprintf(out, n, "AMS %u", static_cast<unsigned>(ams) + 1);
    else if (ams == 33) snprintf(out, n, "AMS 3P");
    else if (isExternal(ams)) snprintf(out, n, "External");
    else snprintf(out, n, "Unit %u", static_cast<unsigned>(ams));
}

inline void unitShortName(uint8_t ams, char* out, size_t n) {
    if (ams <= 3) snprintf(out, n, "A%u", static_cast<unsigned>(ams) + 1);
    else if (ams == 33) snprintf(out, n, "3P");
    else if (isExternal(ams)) snprintf(out, n, "Ext");
    else snprintf(out, n, "%u", static_cast<unsigned>(ams));
}

// "AMS 3P slot 3"; the external spool has one slot, so just "External".
inline void trayName(const BambuScreenTray& t, char* out, size_t n) {
    char unit[16];
    unitName(t.ams, unit, sizeof(unit));
    if (isExternal(t.ams)) snprintf(out, n, "%s", unit);
    else snprintf(out, n, "%s slot %u", unit, static_cast<unsigned>(t.slot) + 1);
}

// `unknown` is what a present tray without a type says: "?" in a cell,
// "Unknown" on the card.
inline const char* materialText(const BambuScreenTray& t, const char* unknown = "?") {
    if (!t.present) return "Empty";
    if (t.described && t.type[0]) return t.type;
    return unknown;
}

// "812g", or "1.2k" when the full number does not fit; false for no number.
inline bool gramsText(int32_t grams, char* out, size_t n, int maxChars) {
    if (grams < 0 || n == 0) return false;
    snprintf(out, n, "%ldg", static_cast<long>(grams));
    if (static_cast<int>(strlen(out)) <= maxChars) return true;
    if (grams >= 1000) {
        snprintf(out, n, "%ld.%ldk", static_cast<long>(grams / 1000), static_cast<long>((grams % 1000) / 100));
        if (static_cast<int>(strlen(out)) <= maxChars) return true;
        snprintf(out, n, "%ldk", static_cast<long>(grams / 1000));
        if (static_cast<int>(strlen(out)) <= maxChars) return true;
    }
    out[0] = '\0';
    return false;
}

// ---- grid placement --------------------------------------------------------

struct UnitRun {
    uint8_t ams;
    uint8_t first;
    uint8_t count;
};

// A row of cells. Units short enough share a row; a longer unit takes rows of
// its own and only its first row carries the unit label.
struct LineSpec {
    uint8_t firstUnit;
    uint8_t units;
    uint8_t cells;
    uint8_t row;  // 0 for a unit's first row
};

struct GridFit {
    int cols;
    int lines;
    int cellW;
    int cellH;
};

inline int collectUnits(const BambuScreenState& s, UnitRun* out) {
    int n = 0;
    for (int i = 0; i < trayCount(s); i++) {
        if (n > 0 && out[n - 1].ams == s.trays[i].ams) {
            out[n - 1].count++;
        } else {
            out[n++] = {s.trays[i].ams, static_cast<uint8_t>(i), 1};
        }
    }
    return n;
}

inline int planLines(const UnitRun* units, int unitCount, int cols, LineSpec* lines) {
    int n = 0;
    for (int u = 0; u < unitCount; u++) {
        const int count = units[u].count;
        if (count <= cols) {
            LineSpec* last = n > 0 ? &lines[n - 1] : nullptr;
            const bool lastShares = last && units[last->firstUnit].count <= cols;
            if (lastShares && last->cells + count <= cols) {
                last->units++;
                last->cells = static_cast<uint8_t>(last->cells + count);
                continue;
            }
            lines[n++] = {static_cast<uint8_t>(u), 1, static_cast<uint8_t>(count), 0};
            continue;
        }
        for (int r = 0; r * cols < count; r++) {
            const int left = count - r * cols;
            lines[n++] = {static_cast<uint8_t>(u), 1, static_cast<uint8_t>(left < cols ? left : cols),
                          static_cast<uint8_t>(r)};
        }
    }
    return n;
}

inline GridFit fitGrid(const UnitRun* units, int unitCount, int cols, const Rect& body) {
    LineSpec lines[MAX_TRAYS];
    const int n = planLines(units, unitCount, cols, lines);
    GridFit fit{cols, n, body.w, 0};
    int fixedH = 0;
    for (int i = 0; i < n; i++) {
        const LineSpec& l = lines[i];
        const int w = (body.w - (l.cells - 1) * CELL_GAP - (l.units - 1) * (UNIT_GAP - CELL_GAP)) / l.cells;
        if (w < fit.cellW) fit.cellW = w;
        if (l.row == 0) fixedH += LABEL_H;
        if (i > 0) fixedH += l.row > 0 ? CELL_GAP : UNIT_GAP;
    }
    fit.cellH = n > 0 ? (body.h - fixedH) / n : 0;
    return fit;
}

inline bool fitIsGood(const GridFit& f) {
    return f.cellW >= MIN_CELL_W && f.cellH >= MIN_CELL_H &&
           f.cellW * 10 <= f.cellH * MAX_ASPECT_X10 && f.cellH * 10 <= f.cellW * MAX_ASPECT_X10;
}

// The column count that gives the largest cells of a sensible shape. With as
// many columns as trays every unit shares one row, so something always fits.
inline GridFit chooseGrid(const UnitRun* units, int unitCount, const Rect& body) {
    int trays = 0;
    for (int u = 0; u < unitCount; u++) trays += units[u].count;
    GridFit best{0, 0, 0, 0};
    GridFit fallback{0, 0, 0, 0};
    for (int cols = 1; cols <= trays; cols++) {
        const GridFit f = fitGrid(units, unitCount, cols, body);
        if (fitIsGood(f) && (best.cols == 0 || f.cellW * f.cellH > best.cellW * best.cellH)) best = f;
        const int side = f.cellW < f.cellH ? f.cellW : f.cellH;
        const int bestSide = fallback.cellW < fallback.cellH ? fallback.cellW : fallback.cellH;
        if (fallback.cols == 0 || side > bestSide) fallback = f;
    }
    return best.cols ? best : fallback;
}

inline void placeGrid(const BambuScreenState& s, Layout& out) {
    UnitRun units[MAX_TRAYS];
    const int unitCount = collectUnits(s, units);
    const Rect body{GRID_X, GRID_Y, GRID_W, GRID_H};
    const GridFit fit = chooseGrid(units, unitCount, body);
    LineSpec lines[MAX_TRAYS];
    const int n = planLines(units, unitCount, fit.cols, lines);
    int y = body.y;
    for (int i = 0; i < n; i++) {
        const LineSpec& l = lines[i];
        if (i > 0) y += l.row > 0 ? CELL_GAP : UNIT_GAP;
        const int cellY = l.row == 0 ? y + LABEL_H : y;
        int x = body.x;
        for (int u = l.firstUnit; u < l.firstUnit + l.units; u++) {
            const int first = units[u].first + l.row * fit.cols;
            const int count = (l.units == 1) ? l.cells : units[u].count;
            if (l.row == 0) {
                out.labels[out.labelCount++] = {{x, y, count * fit.cellW + (count - 1) * CELL_GAP, LABEL_H},
                                                units[u].ams};
            }
            for (int c = 0; c < count; c++) {
                out.cells[out.cellCount++] = {{x, cellY, fit.cellW, fit.cellH}, static_cast<uint8_t>(first + c)};
                x += fit.cellW + CELL_GAP;
            }
            x += UNIT_GAP - CELL_GAP;
        }
        y = cellY + fit.cellH;
    }
}

// The strip under the card: every unit side by side on one row, centred.
inline void placeStrip(const BambuScreenState& s, Layout& out) {
    UnitRun units[MAX_TRAYS];
    const int unitCount = collectUnits(s, units);
    const int n = trayCount(s);
    const int gaps = (n - 1) * CHIP_GAP + (unitCount - 1) * (UNIT_GAP - CHIP_GAP);
    int chipW = (CARD_W - gaps) / n;
    if (chipW > MAX_CHIP_W) chipW = MAX_CHIP_W;
    int x = CARD_X + (CARD_W - (n * chipW + gaps)) / 2;
    for (int u = 0; u < unitCount; u++) {
        const int groupW = units[u].count * chipW + (units[u].count - 1) * CHIP_GAP;
        out.labels[out.labelCount++] = {{x, STRIP_LABEL_Y, groupW, LABEL_H}, units[u].ams};
        for (int c = 0; c < units[u].count; c++) {
            out.cells[out.cellCount++] = {{x, CHIP_Y, chipW, CHIP_H}, static_cast<uint8_t>(units[u].first + c)};
            x += chipW + CHIP_GAP;
        }
        x += UNIT_GAP - CHIP_GAP;
    }
}

inline Layout layoutFor(const BambuScreenState& s) {
    Layout out{};
    out.mode = modeFor(s);
    out.header = {0, 0, SCREEN_W, HEADER_H};
    if (out.mode == Mode::Grid) placeGrid(s, out);
    if (out.mode == Mode::Printing) {
        out.compact = true;
        out.card = {CARD_X, CARD_Y, CARD_W, CARD_H};
        placeStrip(s, out);
    }
    return out;
}

// ---- boxes -----------------------------------------------------------------

// The dark band at the foot of a linked cell, size 2 text in a roomy cell.
inline int linkStripSize(const Rect& cell) { return (cell.h >= 80 && cell.w >= 60) ? 2 : 1; }

inline Rect linkStripRect(const Rect& cell) {
    const int h = textHeight(linkStripSize(cell)) + 6;
    return {cell.x + 1, cell.bottom() - 1 - h, cell.w - 2, h};
}

// Every cell keeps the strip's place, linked or not, so slot numbers and
// materials line up across a row. The slot number takes what is left above
// the material, and all cells of a grid share one size, or none has one.
inline int cellSlotSize(const Rect& cell) {
    const Rect in = inset(cell, CELL_PAD);
    const int room = linkStripRect(cell).y - 1 - in.y;
    if (room >= 2 * textHeight(2) + 2 && in.w >= 36) return 2;
    if (room >= 2 * textHeight(1) + 2) return 1;
    return 0;
}

inline Rect activeMarkRect(const Rect& chip) {
    return {chip.x, chip.bottom() + 1, chip.w, ACTIVE_MARK_H};
}

// The flag of a grid cell: top right, in the slot number's row and at its
// size, so it never meets the slot number, the material or the grams band.
// A cell too narrow for it next to a slot number has none.
inline Rect gridFlagRect(const Rect& cell) {
    const Rect in = inset(cell, CELL_PAD);
    const int size = cellSlotSize(cell) == 2 ? 2 : 1;
    const int w = GLYPH_W * size + 4, h = GLYPH_H * size + 2;
    if (w + GLYPH_W * size + 2 > in.w) return {cell.x, cell.y, 0, 0};
    return {in.right() - w, in.y, w, h};
}

// The flag of a chip: at its foot, centred. A chip under 10 pixels has none.
inline Rect chipFlagRect(const Rect& chip) {
    const int w = chip.w - 2 < 10 ? chip.w - 2 : 10;
    if (w < GLYPH_W + 2) return {chip.x, chip.y, 0, 0};
    const int h = GLYPH_H + 2;
    return {chip.x + (chip.w - w) / 2, chip.bottom() - 2 - h, w, h};
}

inline Rect flagTextBox(const Rect& flag) { return inset(flag, 1); }
inline int flagTextSize(const Rect& flag) { return flag.h >= textHeight(2) + 2 ? 2 : 1; }

// ---- the printing card ---------------------------------------------------------

// Lines of the card, top to bottom. When they do not all fit, the job name
// goes first and the grams used next; the grams left always stay.
enum CardLine : uint8_t { CARD_TITLE, CARD_JOB, CARD_MATERIAL, CARD_FLAG, CARD_TRAY, CARD_GRAMS, CARD_USED, CARD_LINES };

struct CardPlan {
    Rect line[CARD_LINES];
    bool shown[CARD_LINES];
    char flagText[TextItem::TEXT_MAX];
    uint8_t flagSize;
};

// What the flagged tray's spool really is, in words, at size 2 when one of
// them fits, else size 1.
inline void cardFlagWords(const BambuScreenTray& t, int width, char* out, size_t n, uint8_t& size) {
    char options[2][TextItem::TEXT_MAX] = {"", ""};
    const bool material = t.materialMismatch, color = t.colorMismatch;
    if (material && t.spoolType[0]) {
        snprintf(options[0], sizeof(options[0]), color ? "! Spool: %s, other colour" : "! Spool: %s", t.spoolType);
        if (color) snprintf(options[1], sizeof(options[1]), "! Spool: %s, colour", t.spoolType);
    } else if (material) {
        snprintf(options[0], sizeof(options[0]), color ? "! Spool type and colour differ" : "! Spool type differs");
    } else {
        snprintf(options[0], sizeof(options[0]), "! Spool colour differs");
    }
    for (int sz = 2; sz >= 1; sz--) {
        for (const char* o : options) {
            if (o[0] && textWidth(o, sz) <= width) {
                snprintf(out, n, "%s", o);
                size = static_cast<uint8_t>(sz);
                return;
            }
        }
    }
    copyFitted(out, n, options[1][0] ? options[1] : options[0], width / GLYPH_W);
    size = 1;
}

inline CardPlan cardPlan(const BambuScreenState& s, const Rect& card) {
    CardPlan p{};
    const BambuScreenTray& t = s.trays[activeIndex(s)];
    const int x = card.x + CARD_PAD, w = card.w - 2 * CARD_PAD;
    int h[CARD_LINES] = {16, 8, 24, 0, 16, 16, 8};
    const bool shown[CARD_LINES] = {true, s.job[0] != '\0', true, isFlagged(t), true, true, s.usageKnown};
    memcpy(p.shown, shown, sizeof(shown));
    if (p.shown[CARD_FLAG]) {
        cardFlagWords(t, w - 4, p.flagText, sizeof(p.flagText), p.flagSize);
        h[CARD_FLAG] = textHeight(p.flagSize) + 4;
    }
    const int avail = card.h - 2 * CARD_VPAD;
    const CardLine dropOrder[] = {CARD_JOB, CARD_USED};
    int lines = 0, sum = 0;
    for (int i = 0; i < CARD_LINES; i++) if (p.shown[i]) { lines++; sum += h[i]; }
    for (CardLine drop : dropOrder) {
        if (sum + (lines - 1) * CARD_MIN_GAP <= avail || !p.shown[drop]) continue;
        p.shown[drop] = false;
        lines--;
        sum -= h[drop];
    }
    int gap = lines > 1 ? (avail - sum) / (lines - 1) : 0;
    if (gap > CARD_MAX_GAP) gap = CARD_MAX_GAP;
    if (gap < 0) gap = 0;
    int y = card.y + CARD_VPAD + (avail - sum - gap * (lines - 1)) / 2;
    for (int i = 0; i < CARD_LINES; i++) {
        if (!p.shown[i]) continue;
        p.line[i] = {x, y, w, h[i]};
        y += h[i] + gap;
    }
    return p;
}

inline uint32_t headerFill(const BambuScreenState& s) {
    const bool staged = s.staged && s.phase != BambuScreenState::Phase::Offline;
    return staged ? COLOR_STAGED_BG : COLOR_HEADER_BG;
}

// White then black, so the frame shows on every filament colour.
template <class Fn>
inline void activeFrame(const Rect& r, bool compact, Fn&& fn) {
    fn(Box{r, COLOR_FRAME_OUTER, false});
    if (compact) {
        fn(Box{inset(r, 1), COLOR_FRAME_INNER, false});
        fn(Box{activeMarkRect(r), COLOR_FRAME_OUTER, true});
        return;
    }
    fn(Box{inset(r, 1), COLOR_FRAME_OUTER, false});
    fn(Box{inset(r, 2), COLOR_FRAME_INNER, false});
}

template <class Fn>
inline void flagBoxes(const Rect& flag, Fn&& fn) {
    if (flag.w <= 0) return;
    fn(Box{flag, COLOR_FLAG_BG, true});
    fn(Box{flag, COLOR_FLAG_INK, false});
}

// Every rectangle of the screen, in drawing order; texts go on top of them.
template <class Fn>
inline void forEachBox(const BambuScreenState& s, const Layout& l, Fn&& fn) {
    fn(Box{l.header, headerFill(s), true});
    if (l.mode == Mode::Printing) {
        fn(Box{l.card, trayFill(s.trays[activeIndex(s)]), true});
        fn(Box{l.card, COLOR_CELL_EDGE, false});
        const CardPlan plan = cardPlan(s, l.card);
        if (plan.shown[CARD_FLAG]) flagBoxes(plan.line[CARD_FLAG], fn);
    }
    for (int i = 0; i < l.cellCount; i++) {
        const Cell& c = l.cells[i];
        const BambuScreenTray& t = s.trays[c.tray];
        fn(Box{c.rect, trayFill(t), true});
        if (!l.compact && hasLinkStrip(t)) fn(Box{linkStripRect(c.rect), COLOR_LINK_BG, true});
        fn(Box{c.rect, t.present ? COLOR_CELL_EDGE : COLOR_EMPTY_EDGE, false});
        if (isActive(s, c.tray)) activeFrame(c.rect, l.compact, fn);
        if (isFlagged(t)) flagBoxes(l.compact ? chipFlagRect(c.rect) : gridFlagRect(c.rect), fn);
    }
}

// ---- texts -----------------------------------------------------------------

template <class Fn>
inline void emitText(Fn&& fn, const char* text, const Rect& box, Anchor a, int size, uint32_t color) {
    TextItem t{};
    snprintf(t.text, sizeof(t.text), "%s", text);
    t.box = box;
    t.anchor = a;
    t.size = static_cast<uint8_t>(size);
    t.color = color;
    fn(static_cast<const TextItem&>(t));
}

// The largest size, up to maxSize, at which `text` fits whole; if none, the
// text cut to fit at size 1. Nothing when even that says too little. Size 3
// keeps two pixels clear on each side so it never looks wedged in.
template <class Fn>
inline void emitFitted(Fn&& fn, const char* text, const Rect& box, int maxSize, uint32_t color) {
    for (int size = maxSize; size >= 1; size--) {
        const int slack = size >= 3 ? 4 : 0;
        if (textFits(text, size, box.w - slack, box.h)) {
            emitText(fn, text, box, Anchor::MiddleCenter, size, color);
            return;
        }
    }
    char cut[TextItem::TEXT_MAX];
    if (box.h >= GLYPH_H && fitText(cut, sizeof(cut), text, 1, box.w)) {
        emitText(fn, cut, box, Anchor::MiddleCenter, 1, color);
    }
}

// Offline first, then a staged spool, then trays to check while idle.
inline void headerWords(const BambuScreenState& s, char* buf, size_t n, const char*& text, uint32_t& color) {
    using Phase = BambuScreenState::Phase;
    if (s.phase == Phase::Offline) { text = "Printer offline"; color = COLOR_ALERT; return; }
    if (s.staged) { text = "Put spool in a tray"; color = COLOR_INK_DARK; return; }
    const int flagged = flaggedCount(s);
    if (s.phase == Phase::Idle && flagged > 0) {
        snprintf(buf, n, "! Check %d tray%s", flagged, flagged == 1 ? "" : "s");
        text = buf;
        color = COLOR_FLAG_TEXT;
        return;
    }
    switch (s.phase) {
        case Phase::Preparing: text = "Getting file"; color = COLOR_ACCENT; return;
        case Phase::Printing: text = "Printing"; color = COLOR_TEXT; return;
        case Phase::Finished: text = "Finished"; color = COLOR_OK; return;
        case Phase::Stopped: text = "Stopped"; color = COLOR_TEXT; return;
        default: text = "Ready"; color = COLOR_ACCENT; return;
    }
}

template <class Fn>
inline void headerTexts(const BambuScreenState& s, const Layout& l, Fn&& fn) {
    char words[24];
    const char* text;
    uint32_t color;
    headerWords(s, words, sizeof(words), text, color);
    Rect box{l.header.x + HEADER_PAD, l.header.y, l.header.w - 2 * HEADER_PAD, l.header.h};
    // Trays left out for lack of room: a small "+N" at the right end. Not
    // beside the staged instruction, which needs the whole width.
    if (s.traysOmitted > 0 && l.mode != Mode::Message && !s.staged) {
        char more[8];
        snprintf(more, sizeof(more), "+%u", static_cast<unsigned>(s.traysOmitted));
        const int w = textWidth(more, 1);
        emitText(fn, more, {box.right() - w, box.y, w, box.h}, Anchor::MiddleRight, 1, COLOR_SUBTEXT);
        box.w -= w + GLYPH_W;
    }
    char layers[24] = "";
    const bool printing = s.phase == BambuScreenState::Phase::Printing && !s.staged;
    if (printing && s.layer > 0 && s.totalLayers > 0) {
        snprintf(layers, sizeof(layers), "%ld/%ld", static_cast<long>(s.layer), static_cast<long>(s.totalLayers));
    }
    if (layers[0] && textWidth(text, 2) + textWidth(layers, 2) + 2 * GLYPH_W <= box.w) {
        emitText(fn, text, box, Anchor::MiddleLeft, 2, color);
        emitText(fn, layers, box, Anchor::MiddleRight, 2, COLOR_ACCENT);
        return;
    }
    emitFitted(fn, text, box, 2, color);
}

template <class Fn>
inline void messageTexts(const BambuScreenState& s, Fn&& fn) {
    const bool offline = s.phase == BambuScreenState::Phase::Offline;
    const int x = HEADER_PAD, w = SCREEN_W - 2 * HEADER_PAD;
    if (offline) {
        emitFitted(fn, "Waiting for", {x, 84, w, 16}, 2, COLOR_TEXT);
        emitFitted(fn, "the printer", {x, 104, w, 16}, 2, COLOR_TEXT);
        emitFitted(fn, "Check that it is on", {x, 140, w, 8}, 1, COLOR_SUBTEXT);
        emitFitted(fn, "and on the same Wi-Fi", {x, 152, w, 8}, 1, COLOR_SUBTEXT);
        return;
    }
    emitFitted(fn, "No trays", {x, 96, w, 16}, 2, COLOR_TEXT);
    emitFitted(fn, "The printer reports no filament", {x, 128, w, 8}, 1, COLOR_SUBTEXT);
}

template <class Fn>
inline void cardTexts(const BambuScreenState& s, const Layout& l, Fn&& fn) {
    const BambuScreenTray& t = s.trays[activeIndex(s)];
    const uint32_t ink = trayInk(t);
    const CardPlan p = cardPlan(s, l.card);
    char buf[TextItem::TEXT_MAX];

    emitFitted(fn, "Printing", p.line[CARD_TITLE], 2, ink);
    if (p.shown[CARD_JOB]) emitFitted(fn, s.job, p.line[CARD_JOB], 1, ink);
    emitFitted(fn, materialText(t, "Unknown"), p.line[CARD_MATERIAL], 3, ink);
    if (p.shown[CARD_FLAG]) {
        const Rect& band = p.line[CARD_FLAG];
        emitText(fn, p.flagText, {band.x + 2, band.y + 2, band.w - 4, textHeight(p.flagSize)}, Anchor::MiddleCenter,
                 p.flagSize, COLOR_FLAG_INK);
    }
    trayName(t, buf, sizeof(buf));
    emitFitted(fn, buf, p.line[CARD_TRAY], 2, ink);

    if (t.linked && t.gramsLeft >= 0) {
        snprintf(buf, sizeof(buf), "%ld g left", static_cast<long>(t.gramsLeft));
    } else {
        snprintf(buf, sizeof(buf), "%s", t.linked ? "Spool linked" : "No spool scanned");
    }
    emitFitted(fn, buf, p.line[CARD_GRAMS], 2, ink);

    if (p.shown[CARD_USED]) {
        const float used = s.activeUsedGrams > 0.0f ? s.activeUsedGrams : 0.0f;
        snprintf(buf, sizeof(buf), "%.1f g used", static_cast<double>(used));
        emitFitted(fn, buf, p.line[CARD_USED], 1, ink);
    }
}

template <class Fn>
inline void labelTexts(const Layout& l, Fn&& fn) {
    char name[16];
    for (int i = 0; i < l.labelCount; i++) {
        const UnitLabel& u = l.labels[i];
        unitName(u.ams, name, sizeof(name));
        if (!textFits(name, 1, u.box.w, u.box.h)) unitShortName(u.ams, name, sizeof(name));
        // The external spool's chip has no slot number: a full strip leaves
        // it one chip wide, too narrow for "Ext", so it gets a single letter.
        if (!textFits(name, 1, u.box.w, u.box.h) && isExternal(u.ams)) snprintf(name, sizeof(name), "E");
        if (textFits(name, 1, u.box.w, u.box.h)) emitText(fn, name, u.box, Anchor::TopLeft, 1, COLOR_SUBTEXT);
    }
}

// "Empty" where it fits whole, a dash where it does not: never a stub.
template <class Fn>
inline void emitEmpty(Fn&& fn, const Rect& box, int maxSize) {
    const char* word = textFits("Empty", 1, box.w, box.h) ? "Empty" : "-";
    emitFitted(fn, word, box, maxSize, COLOR_EMPTY_TEXT);
}

// A grid cell: slot number top left, material in the middle, and on a linked
// tray a dark band with the grams left. The external spool has one slot, so
// no number. A flagged tray gets its "!" top right and still names the
// printer's material: that is what the printer will use.
template <class Fn>
inline void gridCellTexts(const BambuScreenTray& t, const Rect& cell, Fn&& fn) {
    const Rect in = inset(cell, CELL_PAD);
    const uint32_t ink = trayInk(t);
    const Rect strip = linkStripRect(cell);
    if (hasLinkStrip(t)) {
        const int size = linkStripSize(cell);
        const Rect box{in.x, strip.y + 2, in.w, textHeight(size)};
        char grams[12];
        if (gramsText(t.gramsLeft, grams, sizeof(grams), in.w / (GLYPH_W * size))) {
            emitText(fn, grams, box, Anchor::MiddleCenter, size, COLOR_TEXT);
        } else if (textFits("linked", 1, box.w, box.h)) {
            emitText(fn, "linked", box, Anchor::MiddleCenter, 1, COLOR_TEXT);
        }
    }
    const int slotSize = cellSlotSize(cell);
    int top = in.y;
    if (slotSize) {
        if (!isExternal(t.ams)) {
            char slot[4];
            snprintf(slot, sizeof(slot), "%u", static_cast<unsigned>(t.slot) + 1);
            emitText(fn, slot, {in.x, in.y, textWidth(slot, slotSize), textHeight(slotSize)}, Anchor::TopLeft,
                     slotSize, ink);
        }
        top += textHeight(slotSize) + 2;
    }
    Rect box{in.x, top, in.w, strip.y - 1 - top};
    const Rect flag = gridFlagRect(cell);
    if (isFlagged(t) && flag.w > 0) {
        emitText(fn, "!", flagTextBox(flag), Anchor::MiddleCenter, flagTextSize(flag), COLOR_FLAG_INK);
        if (!slotSize) box.w = flag.x - 1 - in.x;
    }
    if (!t.present) emitEmpty(fn, box, 2);
    else emitFitted(fn, materialText(t), box, 3, ink);
}

// A chip of the strip under the card: slot number, the material when it
// fits, and a flagged tray's "!" at its foot.
template <class Fn>
inline void chipTexts(const BambuScreenTray& t, const Rect& chip, Fn&& fn) {
    const Rect in = inset(chip, 2);
    const uint32_t ink = trayInk(t);
    const Rect slotBox{in.x, in.y + 1, in.w, textHeight(1)};
    if (!isExternal(t.ams)) {
        char slot[4];
        snprintf(slot, sizeof(slot), "%u", static_cast<unsigned>(t.slot) + 1);
        if (textFits(slot, 1, slotBox.w, slotBox.h)) emitText(fn, slot, slotBox, Anchor::MiddleCenter, 1, ink);
    }
    if (!t.present) return;
    int matBottom = in.bottom();
    const Rect flag = chipFlagRect(chip);
    if (isFlagged(t) && flag.w > 0) {
        emitText(fn, "!", flagTextBox(flag), Anchor::MiddleCenter, 1, COLOR_FLAG_INK);
        matBottom = flag.y - 1;
    }
    const Rect matBox{in.x, slotBox.bottom() + 2, in.w, matBottom - slotBox.bottom() - 2};
    emitFitted(fn, materialText(t), matBox, 1, ink);
}

// Every text of the screen.
template <class Fn>
inline void forEachText(const BambuScreenState& s, const Layout& l, Fn&& fn) {
    headerTexts(s, l, fn);
    if (l.mode == Mode::Message) {
        messageTexts(s, fn);
        return;
    }
    if (l.mode == Mode::Printing) cardTexts(s, l, fn);
    labelTexts(l, fn);
    for (int i = 0; i < l.cellCount; i++) {
        const Cell& c = l.cells[i];
        if (l.compact) chipTexts(s.trays[c.tray], c.rect, fn);
        else gridCellTexts(s.trays[c.tray], c.rect, fn);
    }
}

}  // namespace BambuScreenLayout

#endif  // BAMBU_SCREEN_LAYOUT_H
