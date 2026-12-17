// Gcode usage counter tests — #386. The gcode below is hand-written; expected
// grams follow from length x pi x (1.75 / 2)^2 / 1000 x density, which is
// 0.002405282 g per mm at density 1.0.
#include "BambuGcodeUsage.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

static const double G_PER_MM = 0.002405282;

static bool near(double a, double b, double tol = 1e-6) { return std::fabs(a - b) <= tol; }

static bool sameRows(const BambuUsageRow* a, const BambuUsageRow* b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i].layer != b[i].layer || a[i].filament != b[i].filament || a[i].grams != b[i].grams) return false;
    }
    return true;
}

static const char* HEADER =
    "; HEADER_BLOCK_START\n"
    "; total layer number: 3\n"
    "; filament_density: 1.0,1.26,1.26,1.27\n"
    "; filament_diameter: 1.75,1.75,1.75,1.75\n"
    "; HEADER_BLOCK_END\n"
    "M83\n";

static const char* BODY =
    "M620 S0A\n"
    "G1 X10 Y10 E5 F1800\n"          // start-up line, booked on layer 0
    "; CHANGE_LAYER\n"
    "G1 X20 E-0.8\n"                 // retract
    "G1 X30 E0.8\n"                  // unretract cancels it
    "G1 X40 E95\n"                   // layer 0, filament 0: 100 mm
    "; CHANGE_LAYER\n"
    "G1 X50 E10\n"
    "M620 S3A\n"
    "M620.11 S1 I0 E18 F523\n"       // pulls the position back by 18
    "G1 E20\n"                       // net 2
    "G1 X60 E48\n"                   // layer 1, filament 3: 50 mm
    "M620 S0A\n"
    "G1 X70 E30\n"                   // layer 1, filament 0: 10 + 30 = 40 mm
    "; CHANGE_LAYER\n"
    "G1 X80 E.5\n"
    "G1 X90 E-.8\n"
    "G1 X95 E+1.3\n"                 // net +0.5
    "M620 S255\n"                    // unload form, selects nothing
    "G1 X99 E1 ; purge E99\n";       // layer 2, filament 0: 2 mm

static size_t run(const std::string& gcode, BambuUsageRow* rows, size_t cap,
                  BambuGcodeUsage** out, size_t chunk = 0) {
    static BambuGcodeUsage* counter = nullptr;
    delete counter;
    counter = new BambuGcodeUsage(rows, cap);
    if (chunk == 0) {
        counter->feed(gcode.data(), gcode.size());
    } else {
        for (size_t i = 0; i < gcode.size(); i += chunk) {
            counter->feed(gcode.data() + i, std::min(chunk, gcode.size() - i));
        }
    }
    counter->finish();
    *out = counter;
    return counter->rowCount();
}

static void testMainJob() {
    BambuUsageRow rows[16];
    BambuGcodeUsage* c = nullptr;
    const size_t n = run(std::string(HEADER) + BODY, rows, 16, &c);

    CHECK(c->ok(), "a complete job is ok");
    CHECK(n == 4, "one row per layer and filament");
    CHECK(c->layerCount() == 3, "three layer markers give three layers");
    CHECK(c->filamentChanges() == 2, "two changes after the first selection");

    CHECK(rows[0].layer == 0 && rows[0].filament == 0 && near(rows[0].grams, 100 * G_PER_MM),
          "start-up line and layer 0 add up; retract and unretract cancel");
    CHECK(rows[1].layer == 1 && rows[1].filament == 0 && near(rows[1].grams, 40 * G_PER_MM),
          "a filament that comes back in the same layer shares one row");
    CHECK(rows[2].layer == 1 && rows[2].filament == 3 && near(rows[2].grams, 50 * G_PER_MM * 1.27),
          "M620.11 pull-back is taken off, and density is per filament");
    CHECK(rows[3].layer == 2 && rows[3].filament == 0 && near(rows[3].grams, 2 * G_PER_MM),
          "E.5, E-.8, E+1.3 parse; M620 S255 selects nothing; a comment's E is ignored");
    CHECK(near(c->totalGrams(0), 142 * G_PER_MM) && near(c->totalGrams(3), 50 * G_PER_MM * 1.27),
          "totals per filament");
}

static void testChunkingAndLineEndings() {
    const std::string gcode = std::string(HEADER) + BODY;
    BambuUsageRow whole[16], bytes[16], sevens[16], crlf[16];
    BambuGcodeUsage* c = nullptr;
    const size_t n = run(gcode, whole, 16, &c);

    const size_t nBytes = run(gcode, bytes, 16, &c, 1);
    CHECK(nBytes == n && sameRows(whole, bytes, n),
          "one byte at a time gives the same table");

    const size_t nSevens = run(gcode, sevens, 16, &c, 7);
    CHECK(nSevens == n && sameRows(whole, sevens, n),
          "seven bytes at a time gives the same table");

    std::string dos;
    for (char ch : gcode) { if (ch == '\n') dos += '\r'; dos += ch; }
    const size_t nCrlf = run(dos, crlf, 16, &c, 5);
    CHECK(nCrlf == n && sameRows(whole, crlf, n),
          "CRLF line endings give the same table");

    std::string noFinalNewline = gcode.substr(0, gcode.size() - 1);
    BambuUsageRow last[16];
    const size_t nLast = run(noFinalNewline, last, 16, &c);
    CHECK(nLast == n && sameRows(whole, last, n),
          "a last line without a newline still counts");
}

static void testLongLines() {
    std::string config = "; machine_start_gcode = ";
    while (config.size() < 3000) config += "G1 X5 E50 F300\\n";
    const std::string gcode = std::string(HEADER) + config + "\n" + BODY;
    BambuUsageRow rows[16];
    BambuGcodeUsage* c = nullptr;
    const size_t n = run(gcode, rows, 16, &c, 64);
    CHECK(c->ok() && n == 4 && near(c->totalGrams(0), 142 * G_PER_MM),
          "a 3000-character config comment is skipped and the next line parses");

    const std::string start = std::string(HEADER) + "M620 S0A\n; CHANGE_LAYER\n";
    run(start + "G1" + std::string(250, ' ') + "E100\n", rows, 16, &c);
    CHECK(c->damaged() && !c->ok(), "a move cut off by the line limit gives up the table, not a smaller move");

    run(start + "G1 X1 E100 ; " + std::string(400, 'x') + "\n", rows, 16, &c);
    CHECK(c->ok() && near(c->totalGrams(0), 100 * G_PER_MM),
          "a move whose trailing comment is cut off still counts in full");

    const std::string withNul = start + std::string("G1 E1\0 00\n", 10);
    run(withNul, rows, 16, &c);
    CHECK(c->damaged() && !c->ok(), "a NUL inside a move gives up the table");

    run(std::string("; filament_density: 1.0,1.2") + std::string(300, '7') + "\n; filament_diameter: 1.75,1.75\n"
        "M620 S0A\n; CHANGE_LAYER\nG1 E10\n", rows, 16, &c);
    CHECK(c->headerMissing() && !c->ok(), "a header line cut off by the line limit is not trusted");
}

static void testMoveKindsAndGeometry() {
    BambuUsageRow rows[8];
    BambuGcodeUsage* c = nullptr;
    run(std::string(HEADER) + "M620 S0A\n; CHANGE_LAYER\n"
        "G0 X1 E1\nG1 X2 E2\nG2 X3 Y3 I1 J1 E3\nG3 X4 Y4 I1 J1 E4\n", rows, 8, &c);
    CHECK(c->ok() && near(rows[0].grams, 10 * G_PER_MM), "G0, G1, G2 and G3 all extrude");

    run("; filament_density: 1.0,2.0\n; filament_diameter: 1.75,2.85\n"
        "M620 S1A\n; CHANGE_LAYER\nG1 E100\n", rows, 8, &c);
    CHECK(c->ok() && near(rows[0].grams, 100 * 3.14159265358979 * 1.425 * 1.425 / 1000.0 * 2.0),
          "grams follow each filament's own diameter and density");

    run(std::string(HEADER) + "M620 S0A\n; CHANGE_LAYER\nG1 X1 E10\nG1 E-0.8\n"
        "; CHANGE_LAYER\nG1 E0.8\nG1 X2 E5\n", rows, 8, &c);
    CHECK(c->ok() && c->rowCount() == 2 && near(rows[0].grams, 10 * G_PER_MM) && near(rows[1].grams, 5 * G_PER_MM),
          "a retract in one layer and its unretract in the next still cancel");
}

static void testSelectionForms() {
    BambuUsageRow rows[8];
    BambuGcodeUsage* c = nullptr;
    run(std::string(HEADER) +
        "G1 X1 E10\n"            // no filament yet: not counted
        "M620 S0A\n"
        "; CHANGE_LAYER\n"
        "G1 X2 E10\n"
        "M620 S1\n"              // no A: not a selection
        "G1 X3 E10\n"
        "G92 E0\n"
        "G92 E500\n"            // sets a position, extrudes nothing
        "G1 X4 E10\n",
        rows, 8, &c);
    CHECK(c->ok() && c->rowCount() == 1 && rows[0].filament == 0 && near(rows[0].grams, 30 * G_PER_MM),
          "extrusion before a selection is dropped; S<n> without A and G92 add nothing");
    CHECK(c->filamentChanges() == 0, "a single selection is not a change");

    run(std::string(HEADER) + "M620 S0A\n; CHANGE_LAYER\n; CHANGE_LAYER\n; CHANGE_LAYER\nG1 X1 E10\n",
        rows, 8, &c);
    CHECK(c->layerCount() == 3 && c->rowCount() == 1 && rows[0].layer == 2,
          "layers without extrusion count as layers but get no row");
}

static void testWhitespaceAndMarkers() {
    BambuUsageRow rows[8];
    BambuGcodeUsage* c = nullptr;
    const std::string start = std::string(HEADER) + "M620 S0A\n; CHANGE_LAYER\nG1 E100\n";

    run(start + "M620  S3A\nG1 E100\n", rows, 8, &c);
    CHECK(c->ok() && c->rowCount() == 2 && rows[1].filament == 3, "two spaces before S still select");

    run(start + "M620\tS3A\nG1\tE100\n", rows, 8, &c);
    CHECK(c->ok() && c->rowCount() == 2 && rows[1].filament == 3 && near(rows[1].grams, 100 * G_PER_MM * 1.27),
          "tabs separate words like spaces do");

    run(start + "M82\t\nG1 E100\n", rows, 8, &c);
    CHECK(c->absoluteExtrusion() && !c->ok(), "M82 followed by a tab is still absolute extrusion");

    run(start + "M620.10 A0 F623 L0 H0.4 T240 P220 S1\nG1 E100\n", rows, 8, &c);
    CHECK(c->ok() && c->rowCount() == 1 && c->filamentChanges() == 0, "M620.10 is not a selection");

    run(start + "M620 S3A\nM620.11\tE18\nG1 E100\n", rows, 8, &c);
    CHECK(c->ok() && near(rows[1].grams, 82 * G_PER_MM * 1.27), "a tab after M620.11 still gives the pull-back");

    run(start + "G92\tE500\nG1 E100\n", rows, 8, &c);
    CHECK(c->ok() && near(c->totalGrams(0), 200 * G_PER_MM), "a tab after G92 still extrudes nothing");

    run(start + "M620 S3A\nM620.110 E18\nG1 E100\n", rows, 8, &c);
    CHECK(c->ok() && near(rows[1].grams, 100 * G_PER_MM * 1.27), "M620.110 is not M620.11");

    run(start + "G920 E100\n", rows, 8, &c);
    CHECK(c->ok() && near(c->totalGrams(0), 200 * G_PER_MM), "G920 is not G92");

    run(start + "M620 S255\n    M620 S3\nM620 S1 \nG1 E100\n", rows, 8, &c);
    CHECK(c->ok() && c->rowCount() == 1 && c->filamentChanges() == 0,
          "the unload and status forms the slicer writes select nothing and do no damage");

    run(start + std::string(241, ' ') + "; CHANGE_LAYER_COUNT: 99\nG1 E100\n", rows, 8, &c);
    CHECK(c->ok() && c->layerCount() == 1 && c->rowCount() == 1,
          "indentation cannot cut a longer comment down to a layer marker");

    run(start + std::string(240, ' ') + "; filament_density: 2.0,2.0,2.0,2.0\nG1 E100\n", rows, 8, &c);
    CHECK(c->ok() && near(c->totalGrams(0), 200 * G_PER_MM * 2.0),
          "indentation cannot hide a header line");

    run(start + std::string(300, '\t') + "G1 X1 E100\n", rows, 8, &c);
    CHECK(c->ok() && near(c->totalGrams(0), 200 * G_PER_MM), "an indented move counts in full");

    run(start + "; CHANGE_LAYER_COUNT: 99\nG1 E100\n", rows, 8, &c);
    CHECK(c->ok() && c->layerCount() == 1 && c->rowCount() == 1, "a longer comment is not a layer marker");

    run(start + "; CHANGE_LAYER  \nG1 E100\n", rows, 8, &c);
    CHECK(c->ok() && c->layerCount() == 2 && c->rowCount() == 2, "trailing blanks do not hide a layer marker");

    run(start + std::string("; CHANGE_LA\0YER\nG1 E100\n", 24), rows, 8, &c);
    CHECK(c->damaged() && !c->ok(), "a NUL in a comment gives up the table too: it may sit in a marker");

    const std::string full = std::string(HEADER) + "M620 S0A\n; CHANGE_LAYER\nG1 E100" + std::string(248, ' ');
    run(full + "\n", rows, 8, &c);
    const bool lfOk = c->ok() && near(rows[0].grams, 100 * G_PER_MM);
    run(full + "\r\n", rows, 8, &c);
    CHECK(lfOk && c->ok() && near(rows[0].grams, 100 * G_PER_MM),
          "a line of exactly the limit reads the same with LF and CRLF");
}

static void testDamagedNumbers() {
    BambuUsageRow rows[8];
    BambuGcodeUsage* c = nullptr;
    const std::string start = std::string(HEADER) + "M620 S0A\n; CHANGE_LAYER\nG1 E100\n";
    for (const char* bad : {"G1 X5 Einf", "G1 X6 Enan", "G1 X7 E1e9", "G1 E100000", "G1 E100e+", "G1 E1.2.3",
                            "G1 E", "G1 E1e-999", "G1 E0x10", "G1 E-", "G1 E.", "G1 E100 E100e+", "G1 E5 E5",
                            "M620.11 S1 I0 E1x F523", "M620.11 E18 E100e+", "M620 S1Ajunk", "M620 S1B", "M620 SA",
                            "M620 SfooA", "M620 S"}) {
        run(start + bad + "\n", rows, 8, &c);
        CHECK(c->damaged() && !c->ok(), bad);
    }

    const char* body = "M620 S0A\n; CHANGE_LAYER\nG1 E10\n";
    run(std::string("; filament_density: 1e+\n; filament_diameter: 1.75\n") + body, rows, 8, &c);
    CHECK(c->headerMissing() && !c->ok(), "a density with a broken exponent is not read as its first digits");

    run(std::string(HEADER) + "; filament_density: garbage\n" + body, rows, 8, &c);
    CHECK(c->headerMissing() && !c->ok(), "a later unreadable header replaces the earlier one");

    run(std::string("; filament_density: 1.0 , 1.26,,1.27\n; filament_diameter: 1.75,1.75,1.75,1.75\n"
                    "M620 S3A\n; CHANGE_LAYER\nG1 E100\n"), rows, 8, &c);
    CHECK(c->ok() && near(rows[0].grams, 100 * G_PER_MM * 1.27),
          "blanks around a field are fine, and an empty field does not shift the ones after it");

    const char* second = "M620 S1A\n; CHANGE_LAYER\nG1 E10\n";
    run(std::string("; filament_density: 1.0,2.0\n; filament_diameter: 1.75,1.75\n; filament_density: 1.0\n") + second,
        rows, 8, &c);
    const bool densityCleared = c->headerMissing() && !c->ok();
    run(std::string("; filament_density: 1.0,2.0\n; filament_diameter: 1.75,1.75\n; filament_diameter: 1.75\n") + second,
        rows, 8, &c);
    CHECK(densityCleared && c->headerMissing() && !c->ok(),
          "a shorter replacement header leaves no old value behind in the fields it lacks");

    run(std::string("; filament_density: 26\n; filament_diameter: 1.75\n") + body, rows, 8, &c);
    const bool densityTooBig = c->headerMissing() && !c->ok();
    run(std::string("; filament_density: 1.24\n; filament_diameter: 5.5\n") + body, rows, 8, &c);
    CHECK(densityTooBig && c->headerMissing() && !c->ok(), "a density or diameter past the sane limit is refused");

    run(std::string("; filament_density: 1.0,1.0\n; filament_diameter: 1.75,1.7") + std::string(300, '5') + "\n" + body,
        rows, 8, &c);
    CHECK(c->headerMissing() && !c->ok(), "a diameter line cut off by the line limit is not trusted");

    for (const char* odd : {"1e0", "0x1", "inf", "1.2.3", "+", "."}) {
        run(std::string("; filament_density: ") + odd + "\n; filament_diameter: 1.75\n" + body, rows, 8, &c);
        CHECK(c->headerMissing() && !c->ok(), odd);
    }
}

static void testFailures() {
    BambuUsageRow rows[16];
    BambuGcodeUsage* c = nullptr;

    run(std::string(HEADER) + BODY, rows, 2, &c);
    CHECK(c->overflowed() && !c->ok() && c->rowCount() == 2, "a full table is reported, not overrun");

    run(std::string("M83\n") + BODY, rows, 16, &c);
    CHECK(c->headerMissing() && !c->ok(), "no density or diameter is reported");

    run(std::string("; filament_density: 1.0,1.26\n; filament_diameter: 1.75,1.75\n") + BODY, rows, 16, &c);
    CHECK(c->headerMissing() && !c->ok(), "a used filament without a density is reported");

    run(std::string(HEADER) + "M82\n" + BODY, rows, 16, &c);
    CHECK(c->absoluteExtrusion() && !c->ok(), "absolute extrusion is reported as unsupported");

    run(std::string(HEADER) + "M620 S40A\n; CHANGE_LAYER\nG1 X1 E10\n", rows, 16, &c);
    CHECK(c->overflowed() && !c->ok() && c->rowCount() == 0, "a filament number past the limit is refused");

    BambuGcodeUsage unfinished(rows, 16);
    unfinished.feed(HEADER, strlen(HEADER));
    CHECK(!unfinished.ok(), "a table is not ok before finish()");

    const char* body = "M620 S0A\n; CHANGE_LAYER\nG1 E10\n";
    for (const char* bad : {"nan", "inf", "1e100", "-1.24", "0"}) {
        run(std::string("; filament_density: ") + bad + "\n; filament_diameter: 1.75\n" + body, rows, 16, &c);
        const bool refusedDensity = c->headerMissing() && !c->ok();
        run(std::string("; filament_density: 1.24\n; filament_diameter: ") + bad + "\n" + body, rows, 16, &c);
        CHECK(refusedDensity && c->headerMissing() && !c->ok(), bad);
    }

    run("; filament_density: 1.0,nan\n; filament_diameter: 1.75,inf\n" + std::string(body), rows, 16, &c);
    CHECK(c->ok() && near(rows[0].grams, 10 * G_PER_MM), "a bad number for a filament that never prints is harmless");
}

static void testLimitsAndReuse() {
    static BambuUsageRow rows[8];
    std::string many = std::string(HEADER) + "M620 S0A\n";
    for (int i = 0; i < BambuGcodeUsage::MAX_LAYERS; i++) many += "; CHANGE_LAYER\n";
    BambuGcodeUsage* c = nullptr;
    run(many + "G1 E10\n", rows, 8, &c);
    CHECK(c->ok() && c->layerCount() == 65535 && rows[0].layer == 65534, "65535 layers fit");

    run(many + "; CHANGE_LAYER\nG1 E10\n", rows, 8, &c);
    CHECK(c->overflowed() && !c->ok() && c->rowCount() == 0,
          "one layer more is refused, and its extrusion is not booked on a wrong layer");

    std::string swaps = std::string(HEADER);
    for (int i = 0; i < 70000; i++) swaps += (i % 2) ? "M620 S1A\n" : "M620 S0A\n";
    run(swaps, rows, 8, &c);
    CHECK(c->filamentChanges() == 69999, "the change count does not wrap at 65536");

    BambuGcodeUsage counter(rows, 8);
    const std::string job = std::string(HEADER) + "M620 S0A\n; CHANGE_LAYER\nG1 E100\n";
    counter.feed(job.data(), job.size());
    counter.finish();
    counter.feed("G1 E1\n; CHANGE_LAYER\n", 22);
    CHECK(counter.finish() && counter.rowCount() == 1 && near(rows[0].grams, 100 * G_PER_MM),
          "gcode fed after finish() is ignored, so grams and millimetres never mix");

    counter.reset();
    const std::string next = std::string(HEADER) + "M620 S3A\n; CHANGE_LAYER\nG1 E50\n";
    counter.feed(next.data(), next.size());
    CHECK(counter.finish() && counter.rowCount() == 1 && rows[0].filament == 3 &&
          near(rows[0].grams, 50 * G_PER_MM * 1.27) && counter.layerCount() == 1,
          "reset() starts a clean second job on the same buffer");

    for (const char* only : {"; filament_density: 1.0\n", "; filament_diameter: 1.75\n"}) {
        counter.reset();
        counter.feed(job.data(), job.size());
        counter.finish();
        counter.reset();
        const std::string half = std::string(only) + "M620 S0A\n; CHANGE_LAYER\nG1 E50\n";
        counter.feed(half.data(), half.size());
        CHECK(!counter.finish() && counter.headerMissing(), only);
    }

    counter.reset();
    counter.feed("G1 E1\0\n", 7);
    counter.feed(HEADER, strlen(HEADER));
    counter.feed("M620 S0A\nG1 E77", 15);          // unfinished line, never ended
    counter.reset();
    counter.feed(job.data(), job.size());
    CHECK(counter.finish() && counter.rowCount() == 1 && near(rows[0].grams, 100 * G_PER_MM),
          "reset() after a damaged job and a half-fed line leaves nothing behind");

    counter.reset();
    counter.feed("M620 S3A", 8);                     // selection left without its newline
    counter.reset();
    const std::string tail = std::string("\n") + HEADER + "; CHANGE_LAYER\nG1 E50\n";
    counter.feed(tail.data(), tail.size());
    CHECK(counter.finish() && counter.rowCount() == 0,
          "reset() drops a half-fed line, so the next job's first newline cannot complete it");

    BambuUsageRow a, b;
    memset(&a, 0x00, sizeof(a));
    memset(&b, 0xFF, sizeof(b));
    a.layer = b.layer = 7; a.filament = b.filament = 2; a.grams = b.grams = 1.5f;
    CHECK(sameRows(&a, &b, 1), "rows are compared by their fields, not their padding bytes");
}

// Optional: SPOOLSENSE_BAMBU_GCODE=<path to a plate_N.gcode> prints the totals
// for a real job so they can be compared with the slicer's numbers.
static void reportRealFile() {
    const char* path = getenv("SPOOLSENSE_BAMBU_GCODE");
    if (!path) return;
    FILE* f = fopen(path, "rb");
    if (!f) { printf("  cannot open %s\n", path); failures++; return; }
    static BambuUsageRow rows[8192];
    BambuGcodeUsage counter(rows, 8192);
    char buf[4096];
    size_t got;
    while ((got = fread(buf, 1, sizeof(buf), f)) > 0) counter.feed(buf, got);
    fclose(f);
    const bool ok = counter.finish();
    if (!ok) {
        // The rows are not grams, or not complete, when the table is refused.
        printf("  real file: table refused (overflow=%d header=%d absolute=%d damaged=%d)\n", counter.overflowed(),
               counter.headerMissing(), counter.absoluteExtrusion(), counter.damaged());
        failures++;
        return;
    }
    printf("  real file: ok=%d layers=%u rows=%zu changes=%u\n", ok, counter.layerCount(),
           counter.rowCount(), counter.filamentChanges());
    for (uint8_t i = 0; i < BambuGcodeUsage::MAX_FILAMENTS; i++) {
        const float g = counter.totalGrams(i);
        if (g > 0) printf("  real file: filament %u = %.2f g\n", i, g);
    }
}

int main() {
    printf("=== Bambu gcode usage tests ===\n");
    testMainJob();
    testChunkingAndLineEndings();
    testLongLines();
    testMoveKindsAndGeometry();
    testSelectionForms();
    testWhitespaceAndMarkers();
    testDamagedNumbers();
    testFailures();
    testLimitsAndReuse();
    reportRealFile();
    printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
