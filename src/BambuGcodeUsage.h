#ifndef BAMBU_GCODE_USAGE_H
#define BAMBU_GCODE_USAGE_H

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

// BambuGcodeUsage — builds a table of filament used per layer from the gcode
// inside a Bambu .gcode.3mf (issue #386).
//
// The gcode is fed in chunks of any size, so it can come straight out of an
// unzip stream. Rules, checked against a P3C job (215 layers, 2 filaments):
//   ; CHANGE_LAYER             a new layer starts
//   M620 S<n>A                 filament n (0-based) becomes active
//   G... E<x>                  relative extrusion; only the net positive travel
//                              counts, so a retract and its unretract cancel out
//   G92                        sets a position and extrudes nothing
//   M620.11 ... E<x>, x > 0    pulls the position back during a filament change
//   ; filament_density: ...    g/cm3 per filament
//   ; filament_diameter: ...   mm per filament
//
// Layers are 0-based here; the printer's layer_num is 1-based. Extrusion before
// the first layer marker (the start-up line) is booked on layer 0.
//
// Rows hold millimetres while feeding and grams after finish(), because the
// density is only needed once. Rows come out sorted by layer, one row per
// layer and filament.
//
// The file comes from the network, so anything odd makes the table not ok()
// rather than quietly wrong: a NUL byte, a code line cut short, a number that
// is not a plain in-range decimal, a selection with trailing junk, too many
// layers or rows. The slicer writes plain decimals only ("E.03644", "E-.8"),
// so "1e5", "inf" and "nan" are treated as damage.
//
// Pure logic: no heap, no Arduino. The caller owns the row buffer.

struct BambuUsageRow {
    uint16_t layer;
    uint8_t filament;
    float grams;
};

class BambuGcodeUsage {
public:
    static constexpr size_t MAX_FILAMENTS = 32;
    // Not LINE_MAX: <limits.h> defines that as a macro on the ESP32 toolchain.
    static constexpr size_t MAX_LINE_LENGTH = 256;
    static constexpr int MAX_LAYERS = 65535;
    // One move never extrudes this much.
    static constexpr double MAX_E_MM = 100000.0;
    static constexpr double MAX_DENSITY = 25.0;
    static constexpr double MAX_DIAMETER_MM = 5.0;

    BambuGcodeUsage(BambuUsageRow* rows, size_t capacity)
        : rows_(rows), capacity_(capacity) {}

    // Starts a new job on the same row buffer.
    void reset() {
        rowCount_ = 0;
        lineLen_ = 0;
        lineLong_ = false;
        memset(density_, 0, sizeof(density_));
        memset(diameter_, 0, sizeof(diameter_));
        layer_ = -1;
        filament_ = -1;
        selections_ = 0;
        pos_ = 0.0;
        segMm_ = 0.0;
        finished_ = overflowed_ = headerBad_ = headerMissing_ = absolute_ = damaged_ = false;
    }

    // Ignored after finish(): the rows are grams by then.
    void feed(const char* data, size_t len) {
        if (finished_) return;
        for (size_t i = 0; i < len; i++) {
            const char c = data[i];
            if (c == '\n') {
                endLine();
            } else if (c == '\r') {
                continue;
            } else if (c == '\0') {
                damaged_ = true;  // gcode is text; a NUL may sit where a marker was
            } else if (lineLen_ == 0 && isBlank(c)) {
                continue;  // indentation must not use up the line buffer
            } else if (lineLen_ >= MAX_LINE_LENGTH - 1) {
                lineLong_ = true;
            } else {
                line_[lineLen_++] = c;
            }
        }
    }

    // Closes the last layer and converts the rows to grams. False when the
    // table can't be trusted: see overflowed(), headerMissing(),
    // absoluteExtrusion() and damaged().
    bool finish() {
        if (finished_) return ok();
        endLine();
        closeSegment();
        finished_ = true;
        headerMissing_ = headerBad_;
        for (size_t i = 0; i < rowCount_ && !headerMissing_; i++) {
            const uint8_t f = rows_[i].filament;
            if (density_[f] <= 0.0f || diameter_[f] <= 0.0f) headerMissing_ = true;
        }
        if (headerMissing_) return false;
        for (size_t i = 0; i < rowCount_; i++) {
            const double grams = gramsFromMm(rows_[i].grams, rows_[i].filament);
            if (!(grams >= 0.0 && grams < MAX_ROW_GRAMS)) damaged_ = true;
            rows_[i].grams = damaged_ ? 0.0f : static_cast<float>(grams);
        }
        return ok();
    }

    bool ok() const {
        return finished_ && !overflowed_ && !headerMissing_ && !absolute_ && !damaged_;
    }
    bool overflowed() const { return overflowed_; }
    // No usable density or diameter for a filament that printed.
    bool headerMissing() const { return headerMissing_; }
    bool absoluteExtrusion() const { return absolute_; }
    bool damaged() const { return damaged_; }

    size_t rowCount() const { return rowCount_; }
    uint16_t layerCount() const { return static_cast<uint16_t>(layer_ + 1); }

    // Filament changes after the first filament was selected.
    uint32_t filamentChanges() const { return selections_ > 0 ? selections_ - 1 : 0; }

    float totalGrams(uint8_t filament) const {
        double sum = 0.0;
        for (size_t i = 0; i < rowCount_; i++) {
            if (rows_[i].filament == filament) sum += rows_[i].grams;
        }
        return static_cast<float>(sum);
    }

private:
    static constexpr double MAX_ROW_GRAMS = 1.0e6;

    enum class EWord : uint8_t { None, Valid, Invalid };

    BambuUsageRow* rows_;
    size_t capacity_;
    size_t rowCount_ = 0;

    char line_[MAX_LINE_LENGTH];
    size_t lineLen_ = 0;
    bool lineLong_ = false;  // characters past MAX_LINE_LENGTH were dropped

    float density_[MAX_FILAMENTS] = {};
    float diameter_[MAX_FILAMENTS] = {};

    int layer_ = -1;
    int filament_ = -1;
    uint32_t selections_ = 0;
    double pos_ = 0.0;    // extruder position relative to the last counted point
    double segMm_ = 0.0;  // counted since the current row was last updated

    bool finished_ = false;
    bool overflowed_ = false;
    bool headerBad_ = false;
    bool headerMissing_ = false;
    bool absolute_ = false;
    bool damaged_ = false;

    static bool isBlank(char c) { return c == ' ' || c == '\t'; }

    // What follows `word` when the line starts with exactly that word, else
    // nullptr. "M620" must not match "M620.11", nor "; CHANGE_LAYER" a longer
    // comment.
    static const char* after(const char* s, const char* word) {
        const size_t n = strlen(word);
        if (strncmp(s, word, n) != 0) return nullptr;
        if (s[n] != '\0' && !isBlank(s[n])) return nullptr;
        const char* rest = s + n;
        while (isBlank(*rest)) rest++;
        return rest;
    }

    double gramsFromMm(double mm, uint8_t filament) const {
        const double radiusMm = diameter_[filament] / 2.0;
        const double volumeCm3 = mm * 3.14159265358979323846 * radiusMm * radiusMm / 1000.0;
        return volumeCm3 * density_[filament];
    }

    void endLine() {
        line_[lineLen_] = '\0';
        const bool cut = lineLong_;
        lineLen_ = 0;
        lineLong_ = false;
        char* s = line_;
        if (*s == ';') {
            handleComment(s, cut);
            return;
        }
        // A code line that was cut short would be read as a smaller move, so
        // the table is given up, unless only its trailing comment was cut.
        char* comment = strchr(s, ';');
        if (cut && !comment) {
            damaged_ = true;
            return;
        }
        if (comment) *comment = '\0';
        if (*s != '\0') handleCode(s);
    }

    void handleComment(const char* s, bool cut) {
        static const char DENSITY[] = "; filament_density:";
        static const char DIAMETER[] = "; filament_diameter:";
        if (after(s, "; CHANGE_LAYER")) {
            nextLayer();
        } else if (strncmp(s, DENSITY, sizeof(DENSITY) - 1) == 0) {
            if (cut) headerBad_ = true;
            else parseList(s + sizeof(DENSITY) - 1, density_, MAX_DENSITY);
        } else if (strncmp(s, DIAMETER, sizeof(DIAMETER) - 1) == 0) {
            if (cut) headerBad_ = true;
            else parseList(s + sizeof(DIAMETER) - 1, diameter_, MAX_DIAMETER_MM);
        }
    }

    void nextLayer() {
        closeSegment();
        if (layer_ + 1 >= MAX_LAYERS) {
            overflowed_ = true;
            return;
        }
        layer_++;
    }

    void handleCode(const char* s) {
        if (const char* rest = after(s, "M620.11")) {
            double e = 0.0;
            const EWord word = readE(rest - 1, &e);
            if (word == EWord::Invalid) damaged_ = true;
            else if (word == EWord::Valid && e > 0.0) pos_ -= e;
        } else if (const char* params = after(s, "M620")) {
            if (*params == 'S') selectFilament(params + 1);
        } else if (after(s, "M82")) {
            absolute_ = true;
        } else if (s[0] == 'G' && filament_ >= 0 && !after(s, "G92")) {
            extrude(s);
        }
    }

    void extrude(const char* s) {
        double e = 0.0;
        const EWord word = readE(s, &e);
        if (word == EWord::Invalid) damaged_ = true;
        if (word != EWord::Valid) return;
        pos_ += e;
        if (pos_ > 0.0) {
            segMm_ += pos_;
            pos_ = 0.0;
        }
    }

    // "M620 S3A" selects filament 3. "M620 S255" and a number without the A
    // are unload or status forms and select nothing. Anything else glued to
    // the number is damage: it could send the grams to the wrong filament.
    void selectFilament(const char* digits) {
        char* end = nullptr;
        const long n = strtol(digits, &end, 10);
        if (end != digits && (*end == '\0' || isBlank(*end))) return;
        if (end == digits || *end != 'A' || (end[1] != '\0' && !isBlank(end[1]))) {
            damaged_ = true;
            return;
        }
        if (n == 255) return;
        if (n < 0 || n >= static_cast<long>(MAX_FILAMENTS)) {
            closeSegment();
            filament_ = -1;
            overflowed_ = true;
            return;
        }
        if (n == filament_) return;
        closeSegment();
        filament_ = static_cast<int>(n);
        pos_ = 0.0;
        if (selections_ < UINT32_MAX) selections_++;
    }

    // [+-]digits[.digits] with at least one digit. `end` is left on the first
    // character that is not part of the number.
    static bool parseDecimal(const char* s, const char** end, double* out) {
        const char* p = s;
        if (*p == '+' || *p == '-') p++;
        int digits = 0;
        for (; *p >= '0' && *p <= '9'; p++) digits++;
        if (*p == '.') {
            for (p++; *p >= '0' && *p <= '9'; p++) digits++;
        }
        if (digits == 0) return false;
        *end = p;
        *out = strtod(s, nullptr);
        return true;
    }

    // A line carries one E word at most and it must be a whole in-range
    // decimal: "E100e+" is a damaged line, not 100 mm and not zero.
    static EWord readE(const char* s, double* out) {
        EWord found = EWord::None;
        for (const char* p = s + 1; *p; p++) {
            if (*p != 'E' || !isBlank(p[-1])) continue;
            const char* end = nullptr;
            double v = 0.0;
            if (found != EWord::None || !parseDecimal(p + 1, &end, &v)) return EWord::Invalid;
            if ((*end != '\0' && !isBlank(*end)) || !(v > -MAX_E_MM && v < MAX_E_MM)) return EWord::Invalid;
            *out = v;
            found = EWord::Valid;
        }
        return found;
    }

    // Replaces the list. A field that is not a whole sane positive number is
    // stored as 0, which finish() reports if that filament printed.
    static void parseList(const char* s, float* out, double maxValue) {
        memset(out, 0, sizeof(float) * MAX_FILAMENTS);
        for (size_t i = 0; i < MAX_FILAMENTS; i++) {
            const char* field = s;
            while (isBlank(*field)) field++;
            const char* rest = nullptr;
            double v = 0.0;
            bool whole = parseDecimal(field, &rest, &v);
            if (whole) {
                while (isBlank(*rest)) rest++;
                whole = *rest == ',' || *rest == '\0';
            }
            if (whole && v > 0.0 && v <= maxValue) out[i] = static_cast<float>(v);
            const char* comma = strchr(s, ',');
            if (!comma) return;
            s = comma + 1;
        }
    }

    void closeSegment() {
        if (segMm_ <= 0.0 || filament_ < 0) {
            segMm_ = 0.0;
            return;
        }
        const uint16_t layer = layer_ < 0 ? 0 : static_cast<uint16_t>(layer_);
        addToRow(layer, static_cast<uint8_t>(filament_), segMm_);
        segMm_ = 0.0;
    }

    // The rows of the current layer sit at the tail, so a filament that comes
    // back within one layer is added to its existing row. Once a limit was
    // passed nothing more is booked: a later row could land on the wrong layer.
    void addToRow(uint16_t layer, uint8_t filament, double mm) {
        if (overflowed_) return;
        for (size_t i = rowCount_; i > 0 && rows_[i - 1].layer == layer; i--) {
            if (rows_[i - 1].filament == filament) {
                rows_[i - 1].grams = static_cast<float>(rows_[i - 1].grams + mm);
                return;
            }
        }
        if (rowCount_ >= capacity_) {
            overflowed_ = true;
            return;
        }
        rows_[rowCount_++] = {layer, filament, static_cast<float>(mm)};
    }
};

#endif // BAMBU_GCODE_USAGE_H
