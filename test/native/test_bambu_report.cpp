// Bambu report parser tests — #387. The fixtures are messages captured from a
// P3C with an AMS 2 Pro (unit 0) and an AMS 3P (unit 33), with serial numbers,
// ids, names and the download link replaced. Expected values were read off
// the fixtures by hand.
#include "BambuReport.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

static std::string readFixture(const char* name) {
    const std::string path = std::string("fixtures/bambu/") + name;
    std::string data;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) {
        printf("  cannot open %s (run from test/native)\n", path.c_str());
        return data;
    }
    char buf[4096];
    size_t got;
    while ((got = fread(buf, 1, sizeof(buf), f)) > 0) data.append(buf, got);
    fclose(f);
    return data;
}

static bool parseInto(BambuReport* report, const std::string& msg, size_t chunk = 0) {
    static BambuReportParser parser;
    parser.begin(report);
    const size_t step = chunk ? chunk : (msg.size() ? msg.size() : 1);
    for (size_t i = 0; i < msg.size(); i += step) {
        parser.feed(msg.data() + i, msg.size() - i < step ? msg.size() - i : step);
    }
    return parser.finish();
}

static BambuReport report;

static bool parse(const std::string& msg) { return parseInto(&report, msg); }

// Whole and byte by byte must fill the report with the very same bytes.
static bool sameInChunks(const std::string& msg) {
    static BambuReport whole;
    static BambuReport pieces;
    const bool okWhole = parseInto(&whole, msg);
    for (size_t chunk : {size_t{1}, size_t{5}, size_t{1000}}) {
        memset(&pieces, 0xA5, sizeof(pieces));
        if (parseInto(&pieces, msg, chunk) != okWhole || memcmp(&whole, &pieces, sizeof(whole)) != 0) return false;
    }
    return true;
}

static std::string printMsg(const std::string& fields) { return "{\"print\":{" + fields + "}}"; }

static std::string amsMsg(const std::string& units) { return printMsg("\"ams\":{\"ams\":[" + units + "]}"); }

static bool slotIs(const BambuReportSlot& s, int index, const char* type, uint32_t color, const char* infoIdx,
                   int32_t state, int32_t remain) {
    return s.index == index && s.loaded && s.hasType && strcmp(s.type, type) == 0 && s.hasColor && s.color == color &&
           strcmp(s.infoIdx, infoIdx) == 0 && s.hasInfoIdx == (infoIdx[0] != '\0') && s.hasState && s.state == state &&
           s.hasRemain && s.remain == remain && !s.typeTruncated && !s.bare();
}

// spoolPresent() agrees with `bits` for every flat index.
static bool presentAre(const BambuReport& r, uint64_t bits) {
    for (int flat = 0; flat < 64; flat++) {
        if (r.spoolPresent(flat) != (((bits >> flat) & 1) != 0)) return false;
    }
    return true;
}

static bool feeds(BambuSlot got, int ams, int slot) { return got.valid && got.ams == ams && got.slot == slot; }

struct StatusExpectation {
    const char* file;
    BambuGcodeState state;
    int32_t layer;
    int32_t total;
    int32_t percent;
    uint32_t source;
    const char* whiteType;  // unit 0 slot 2 is the one tray that changes between captures
    const char* whiteInfoIdx;
    int32_t whiteState;
};

static const StatusExpectation STATUS[] = {
    {"status_finished_idle.json", BambuGcodeState::Finish, 111, 111, 100, 8454, "PLA", "GFSNL04", 11},
    {"status_prepare.json", BambuGcodeState::Prepare, 111, 111, 0, 8454, "PETG", "GFG99", 11},
    {"status_running_black_layer13.json", BambuGcodeState::Running, 13, 215, 12, 8451, "PETG", "GFG99", 11},
    {"status_running_white_layer14.json", BambuGcodeState::Running, 14, 215, 14, 2, "PETG", "GFG99", 27},
    {"status_running_layer100.json", BambuGcodeState::Running, 100, 215, 61, 8451, "PETG", "GFG99", 27},
    {"status_finish_after_print.json", BambuGcodeState::Finish, 215, 215, 100, 65535, "PETG", "GFG99", 11},
};

static void testStatusFixture(const StatusExpectation& e) {
    const std::string msg = readFixture(e.file);
    const std::string name = std::string(e.file) + ": ";
    CHECK(msg.size() > 17000 && parse(msg), (name + "parses and is usable").c_str());
    const BambuReport& r = report;
    CHECK(r.scanned && r.scanError == BambuJsonError::None && !r.urlTruncated && !r.paramTruncated,
          (name + "scanned clean").c_str());
    CHECK(r.hasCommand && r.command == BambuCommand::PushStatus, (name + "command push_status").c_str());
    CHECK(r.hasGcodeState && r.gcodeState == e.state, (name + "gcode_state").c_str());
    CHECK(r.hasLayerNum && r.layerNum == e.layer && r.hasTotalLayers && r.totalLayers == e.total,
          (name + "layer_num and total_layer_num").c_str());
    CHECK(r.hasPercent && r.percent == e.percent, (name + "mc_percent").c_str());
    CHECK(r.hasSourceId && r.sourceId == e.source,
          (name + "snow of the extruder, not the snow of a nozzle further down").c_str());
    CHECK(r.hasSubtaskName && strcmp(r.subtaskName, "Test+Model") == 0 && !r.subtaskNameTruncated,
          (name + "subtask_name").c_str());
    CHECK(!r.hasResult && !r.project.hasUrl && !r.project.hasParam && !r.project.hasMd5 && !r.project.hasUseAms &&
          r.project.filamentCount == 0,
          (name + "nothing of a project_file").c_str());
    // A status carries plate_idx too, as a number.
    CHECK(r.project.hasPlateIndex && r.project.plateIndex == 1, (name + "plate_idx as a number").c_str());
    CHECK(r.unitsDropped == 0 && r.slotsDropped == 0 && r.filamentsDropped == 0 && r.fieldsRejected == 0,
          (name + "nothing dropped or rejected").c_str());

    CHECK(r.unitCount == 2 && r.units[0].id == 0 && r.units[0].slotCount == 4 && r.units[1].id == 33 &&
          r.units[1].slotCount == 7,
          (name + "unit 0 with 4 slots and unit 33 with 7").c_str());
    const BambuReportSlot* a = r.units[0].slots;
    CHECK(slotIs(a[0], 0, "PLA", 0x56B7E6FF, "GFA00", 11, -1) && slotIs(a[1], 1, "PLA", 0x61C680FF, "GFA00", 11, 94),
          (name + "unit 0 slots 0 and 1").c_str());
    CHECK(slotIs(a[2], 2, e.whiteType, 0xFFFFFFFF, e.whiteInfoIdx, e.whiteState, -1), (name + "unit 0 slot 2").c_str());
    CHECK(a[3].index == 3 && !a[3].loaded && a[3].type[0] == '\0' && !a[3].hasColor && !a[3].hasRemain &&
          a[3].hasState && a[3].state == 160 && a[3].infoIdx[0] == '\0' && !a[3].hasType && !a[3].hasInfoIdx && a[3].bare(),
          (name + "unit 0 slot 3 is empty: only an id and a state").c_str());
    const BambuReportSlot* b = r.units[1].slots;
    CHECK(b[0].index == 0 && !b[0].loaded && b[0].type[0] == '\0' && b[0].hasColor && b[0].color == 0 &&
          b[0].hasState && b[0].state == 27 && b[0].hasRemain && b[0].remain == -1 && b[0].hasType && b[0].hasInfoIdx &&
          !b[0].bare(),
          (name + "unit 33 slot 0 is not described: an empty tray_type, said outright").c_str());
    CHECK(slotIs(b[1], 1, "PLA", 0xFFF144FF, "GFA00", 27, 0) && slotIs(b[2], 2, "PLA", 0xF330F9FF, "GFA00", 27, -1) &&
          slotIs(b[3], 3, "PLA", 0x000000FF, "GFA00", 27, 0),
          (name + "unit 33 slots 1 to 3").c_str());
    CHECK(slotIs(b[4], 4, "PLA", 0xFFFFFFFF, "GFA00", 27, -1) && slotIs(b[5], 5, "PLA", 0xDE4343FF, "GFA00", 27, 0) &&
          slotIs(b[6], 6, "ABS", 0xDE4343FF, "GFB00", 27, -1),
          (name + "unit 33 slots 4 to 6").c_str());
    CHECK(r.hasTrayExistBits && r.trayExistBits == 0xfe000000007ull && presentAre(r, 0xfe000000007ull),
          (name + "tray_exist_bits: unit 0 slots 0 to 2 and all seven slots of unit 33, flat 37 to 43").c_str());
    CHECK(sameInChunks(msg), (name + "the same report whole, byte by byte and in chunks").c_str());
}

struct SpoolExpectation {
    const char* file;
    uint64_t bits;
    int32_t state;     // of unit 0 slot 1
    bool described;
};

static const SpoolExpectation SPOOL[] = {
    {"spool_out_unit0_slot1.json", 0xfe000000005ull, 0, false},
    {"spool_back_present_no_type.json", 0xfe000000007ull, 1, false},
    {"spool_back_reading.json", 0xfe000000007ull, 5, false},
    {"spool_back_settled.json", 0xfe000000007ull, 11, true},
};

static void testSpoolFixture(const SpoolExpectation& e) {
    const std::string msg = readFixture(e.file);
    const std::string name = std::string(e.file) + ": ";
    CHECK(msg.size() > 16000 && parse(msg) && report.fieldsRejected == 0 && report.slotsDropped == 0, (name + "parses clean").c_str());
    const BambuReport& r = report;
    CHECK(r.command == BambuCommand::PushStatus && r.gcodeState == BambuGcodeState::Finish && r.layerNum == 37 &&
          r.totalLayers == 37 && r.percent == 100 && r.sourceId == 8452,
          (name + "an idle printer after a 37-layer print").c_str());
    CHECK(r.hasTrayExistBits && r.trayExistBits == e.bits && presentAre(r, e.bits) && r.spoolPresent(1) == (e.state != 0) && r.spoolPresent(0) &&
          r.spoolPresent(2) && !r.spoolPresent(3) && r.spoolPresent(37),
          (name + "tray_exist_bits").c_str());
    CHECK(r.unitCount == 2 && r.units[0].id == 0 && r.units[0].slotCount == 4 && r.units[1].id == 33 && r.units[1].slotCount == 7,
          (name + "both units with all their slots").c_str());
    const BambuReportSlot& s = r.units[0].slots[1];
    if (e.described) {
        CHECK(slotIs(s, 1, "PLA", 0x61C680FF, "GFA00", 11, -1), (name + "unit 0 slot 1 is PLA again, in its colour").c_str());
    } else {
        CHECK(s.index == 1 && !s.loaded && s.type[0] == '\0' && !s.hasColor && !s.hasRemain && s.infoIdx[0] == '\0' &&
              s.hasState && s.state == e.state && !s.hasType && s.bare(),
              (name + "unit 0 slot 1 is only an id and a state").c_str());
    }
    const BambuReportSlot* a = r.units[0].slots;
    const BambuReportSlot* b = r.units[1].slots;
    CHECK(slotIs(a[0], 0, "PLA", 0x56B7E6FF, "GFA00", 11, -1) && slotIs(a[2], 2, "PETG", 0xFFFFFFFF, "GFG99", 11, -1) &&
          a[3].index == 3 && !a[3].loaded && a[3].state == 160 && b[0].index == 0 && !b[0].loaded && b[0].state == 27 &&
          slotIs(b[1], 1, "PLA", 0xFFF144FF, "GFA00", 27, 0) && slotIs(b[6], 6, "ABS", 0xDE4343FF, "GFB00", 27, -1),
          (name + "the other slots are as in every capture").c_str());
    CHECK(sameInChunks(msg), (name + "the same report whole, byte by byte and in chunks").c_str());
}

static bool bitsAre(const std::string& json, uint64_t expected) {
    return parse(printMsg("\"ams\":{\"tray_exist_bits\":" + json + "}")) && report.hasTrayExistBits &&
           report.trayExistBits == expected && presentAre(report, expected) && report.fieldsRejected == 0;
}

static bool bitsRejected(const std::string& json) {
    return parse(printMsg("\"ams\":{\"tray_exist_bits\":" + json + "}")) && !report.hasTrayExistBits &&
           report.trayExistBits == 0 && presentAre(report, 0) && report.fieldsRejected == 1 && report.usable();
}

static void testTrayExistBits() {
    CHECK(bitsAre("\"0\"", 0) && bitsAre("\"1\"", 1) && bitsAre("\"fe000000007\"", 0xfe000000007ull) &&
          bitsAre("\"FE000000005\"", 0xfe000000005ull) && bitsAre("\"aBcDeF\"", 0xabcdef),
          "hex in either case, of any length");
    CHECK(bitsAre("\"ffffffffffffffff\"", ~0ull) && bitsAre("\"8000000000000000\"", 1ull << 63) &&
          bitsAre("\"0000000000000007\"", 7) && bitsAre("\"123456789abcdef0\"", 0x123456789abcdef0ull),
          "up to sixteen digits, all 64 bits");
    CHECK(bitsRejected("\"10000000000000000\"") && bitsRejected("\"00000000000000007\"") &&
          bitsRejected("\"" + std::string(40, 'f') + "\"") && bitsRejected("\"" + std::string(3000, '0') + "\""),
          "seventeen digits or more are rejected, zeros included");
    CHECK(bitsRejected("\"\"") && bitsRejected("\"g\"") && bitsRejected("\"7g\"") && bitsRejected("\"g7\"") &&
          bitsRejected("\"0x7\"") && bitsRejected("\" 7\"") && bitsRejected("\"7 \"") && bitsRejected("\"-7\"") &&
          bitsRejected("\"fe00000000/\"") && bitsRejected("\"fe00000000:\""),
          "an empty string or anything that is not hex is rejected");
    CHECK(bitsRejected("7") && bitsRejected("0") && bitsRejected("true") && bitsRejected("null") && bitsRejected("1e3"),
          "a value that is not a string is rejected");
    CHECK(parse(printMsg("\"ams\":{\"tray_exist_bits\":[\"7\"],\"zz\":{\"tray_exist_bits\":\"7\"},\"ams\":[{\"id\":\"0\",\"tray_exist_bits\":\"7\","
                         "\"tray\":[{\"id\":\"0\",\"tray_exist_bits\":\"7\"}]}]},\"tray_exist_bits\":\"7\",\"zz\":{\"tray_exist_bits\":\"7\"},"
                         "\"device\":{\"tray_exist_bits\":\"7\"}")) &&
          !report.hasTrayExistBits && report.trayExistBits == 0 && report.fieldsRejected == 1 && report.unitCount == 1 &&
          report.units[0].slotCount == 1,
          "tray_exist_bits is read at print.ams only, and only as a plain value: an array there is rejected");
    CHECK(parse(printMsg("\"ams\":{\"tray_is_bbl_bits\":\"1\",\"tray_read_done_bits\":\"2\",\"tray_reading_bits\":\"4\","
                         "\"tray_hall_out_bits\":\"8\",\"ams_exist_bits\":\"10\",\"tray_exist_bit\":\"20\",\"tray_exist_bitss\":\"40\"}")) &&
          !report.hasTrayExistBits && report.fieldsRejected == 0,
          "the other bit fields next to it are not taken for it");
    CHECK(parse(printMsg("\"ams\":{\"tray_exist_bits\":\"7\",\"tray_exist_bits\":\"zz\"}")) && !report.hasTrayExistBits &&
          report.trayExistBits == 0 && !report.spoolPresent(0) && report.fieldsRejected == 1 &&
          parse(printMsg("\"ams\":{\"tray_exist_bits\":\"zz\",\"tray_exist_bits\":\"5\"}")) && report.hasTrayExistBits &&
          report.trayExistBits == 5,
          "a repeated field: the last one counts, also when it is the bad one");
    CHECK(bitsAre("\"ffffffffffffffff\"", ~0ull) && report.spoolPresent(0) && report.spoolPresent(63) && !report.spoolPresent(64) &&
          !report.spoolPresent(-1) && !report.spoolPresent(65) && !report.spoolPresent(128) && !report.spoolPresent(254) &&
          !report.spoolPresent(-64) && !report.spoolPresent(INT32_MIN) && !report.spoolPresent(INT32_MAX),
          "spoolPresent answers for flat indexes 0 to 63 and says no for any other number");
    CHECK(parse(printMsg("\"layer_num\":3")) && !report.hasTrayExistBits && presentAre(report, 0) &&
          parse(readFixture("project_file.json")) && !report.hasTrayExistBits && presentAre(report, 0),
          "a message without the field reports no spool anywhere");
    CHECK(sameInChunks(printMsg("\"ams\":{\"tray_exist_bits\":\"fe000000007\"}")) &&
          sameInChunks(printMsg("\"ams\":{\"tray_exist_bits\":\"fe00000000x\"}")),
          "the same in any chunking");
}

static void testProjectFile() {
    const std::string msg = readFixture("project_file.json");
    CHECK(parse(msg), "project_file: parses and is usable");
    const BambuReport& r = report;
    const BambuProject& p = r.project;
    CHECK(r.hasCommand && r.command == BambuCommand::ProjectFile, "project_file: command");
    CHECK(r.hasResult && strcmp(r.result, "SUCCESS") == 0, "project_file: result");
    CHECK(p.hasUrl && !r.urlTruncated &&
          strcmp(p.url, "https://example.com/users/0/models/0/US0_0_1.3mf?X-Amz-Expires=3600&X-Amz-Signature=0") == 0,
          "project_file: url");
    CHECK(p.hasParam && !r.paramTruncated && strcmp(p.param, "Metadata/plate_1.gcode") == 0, "project_file: param");
    CHECK(p.hasMd5 && strcmp(p.md5, "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA") == 0, "project_file: md5");
    CHECK(r.hasSubtaskName && strcmp(r.subtaskName, "Test+Model") == 0, "project_file: subtask_name");
    CHECK(p.hasPlateIndex && p.plateIndex == 1, "project_file: plate_idx, here a string");
    CHECK(p.hasUseAms && p.useAms, "project_file: use_ams");
    CHECK(p.filamentCount == 9 && r.filamentsDropped == 0, "project_file: nine gcode filaments");
    CHECK(feeds(p.filamentSlots[0], 33, 3), "project_file: filament 0 comes from unit 33 slot 3");
    CHECK(feeds(p.filamentSlots[3], 0, 2), "project_file: filament 3 comes from unit 0 slot 2");
    bool restUnused = true;
    for (size_t i = 0; i < BambuProject::MAX_FILAMENTS; i++) {
        if (i != 0 && i != 3 && p.filamentSlots[i].valid) restUnused = false;
    }
    CHECK(restUnused, "project_file: every other filament is unused");
    CHECK(!r.hasGcodeState && !r.hasLayerNum && !r.hasTotalLayers && !r.hasPercent && !r.hasSourceId &&
          r.unitCount == 0 && r.fieldsRejected == 0,
          "project_file: no status fields");
    CHECK(sameInChunks(msg), "project_file: the same report whole, byte by byte and in chunks");
}

static void testFilamentSetting() {
    const std::string msg = readFixture("ams_filament_setting.json");
    CHECK(parse(msg), "ams_filament_setting: parses and is usable");
    const BambuReport& r = report;
    CHECK(r.hasCommand && r.command == BambuCommand::AmsFilamentSetting, "ams_filament_setting: command");
    CHECK(r.hasResult && strcmp(r.result, "success") == 0, "ams_filament_setting: result is lower case here");
    CHECK(r.unitCount == 0 && !r.hasSourceId && !r.hasGcodeState && !r.hasLayerNum && r.project.filamentCount == 0 &&
          !r.hasTrayExistBits && r.fieldsRejected == 0,
          "ams_filament_setting: its tray fields are not a slot of a unit");
    CHECK(sameInChunks(msg), "ams_filament_setting: the same report whole, byte by byte and in chunks");
}

static void testTruncatedAndCorrupted() {
    static BambuReport scratch;
    for (const char* file : {"project_file.json", "ams_filament_setting.json", "status_running_white_layer14.json"}) {
        const std::string msg = readFixture(file);
        const size_t body = msg.find_last_of('}') + 1;
        const size_t stride = msg.size() > 5000 ? 53 : 1;
        size_t accepted = 0;
        size_t reportedOk = 0;
        for (size_t len = 0; len < body; len += stride) {
            if (parseInto(&scratch, msg.substr(0, len))) accepted++;
            if (scratch.scanned || scratch.scanError == BambuJsonError::None || scratch.usable()) reportedOk++;
        }
        CHECK(accepted == 0 && reportedOk == 0,
              (std::string(file) + ": cut short at any length it is flagged, with the reason").c_str());
        CHECK(parseInto(&scratch, msg.substr(0, body)) && parseInto(&scratch, msg),
              (std::string(file) + ": whole it is usable, with or without the line end").c_str());

        size_t survived = 0;
        for (size_t at = 0; at < body; at += stride) {
            std::string bad = msg;
            bad[at] = '\x01';
            if (parseInto(&scratch, bad) || scratch.scanned) survived++;
        }
        CHECK(survived == 0, (std::string(file) + ": a control byte anywhere is flagged").c_str());

        // These may or may not leave valid JSON; the point is that nothing breaks.
        size_t usable = 0;
        bool overrun = false;
        for (size_t at = 0; at < body; at += stride) {
            for (char c : {'"', '\\', '{', '}', '[', ']', ',', ':', '\0', '9', '\xFF'}) {
                std::string bad = msg;
                bad[at] = c;
                if (parseInto(&scratch, bad)) usable++;
                if (scratch.unitCount > BambuReport::MAX_UNITS || scratch.project.filamentCount > BambuProject::MAX_FILAMENTS) overrun = true;
            }
        }
        printf("  %s: %zu of the swapped-byte variants were still usable JSON\n", file, usable);
        CHECK(!overrun, (std::string(file) + ": swapped bytes never push a count past its array").c_str());
    }
}

static void testTopLevel() {
    CHECK(parse("{\"info\":{\"command\":\"get_version\",\"layer_num\":5,\"module\":[{\"name\":\"ota\"}]},"
                "\"print\":{\"layer_num\":7},\"system\":{\"command\":\"x\",\"gcode_state\":\"RUNNING\",\"layer_num\":9}}") &&
          report.hasLayerNum && report.layerNum == 7 && !report.hasCommand && !report.hasGcodeState,
          "only the print object is read; info and system are skipped");
    CHECK(parse("{\"system\":{\"command\":\"ledctrl\",\"result\":\"success\"}}") && !report.hasCommand && !report.hasResult,
          "a message without print is usable and empty");
    CHECK(parse("{}") && !report.hasCommand && report.unitCount == 0, "an empty object is usable and empty");
    CHECK(parse("{\"x\":{\"print\":{\"layer_num\":5}},\"y\":[{\"print\":{\"layer_num\":6}}]}") && !report.hasLayerNum,
          "print counts only at the top");
    CHECK(parse("[{\"print\":{\"layer_num\":5}}]") && !report.hasLayerNum, "a top-level array holds no report");
    CHECK(parse("{\"print\":[{\"layer_num\":5}]}") && !report.hasLayerNum, "print as an array holds no report");
    CHECK(parse("{\"print\":\"layer_num\"}") && !report.hasLayerNum, "print as a string holds no report");
    CHECK(parse(printMsg("\"upload\":{\"layer_num\":5,\"command\":\"x\",\"gcode_state\":\"RUNNING\"},\"layer_num\":8")) &&
          report.layerNum == 8 && !report.hasCommand && !report.hasGcodeState,
          "a status field nested one level down is not a status field");
    CHECK(parse(printMsg("\"layer_num\":[5],\"mc_percent\":{\"layer_num\":6}")) && !report.hasLayerNum && !report.hasPercent,
          "a field that is an array or an object is not read");
    CHECK(parse("{\"\\u0070rint\":{\"l\\u0061yer_num\":4}}") && report.hasLayerNum && report.layerNum == 4,
          "escaped key names are the same keys");
    CHECK(!parse("") && !report.scanned && report.scanError == BambuJsonError::Incomplete, "an empty message is flagged");
    CHECK(!parse("{\"print\":{\"layer_num\":7}") && !report.usable() && report.scanError == BambuJsonError::Incomplete,
          "a message cut short is flagged even though a field was read");
    CHECK(!parse("{\"print\":{\"layer_num\":7}}x") && report.scanError == BambuJsonError::Trailing,
          "junk after the message is flagged");
    CHECK(!parse("not json") && report.scanError != BambuJsonError::None, "text that is not JSON is flagged");
}

static void testStatusFields() {
    CHECK(parse(printMsg("\"command\":\"push_status\"")) && report.hasCommand && report.command == BambuCommand::PushStatus,
          "command push_status");
    CHECK(parse(printMsg("\"command\":\"gcode_line\"")) && report.hasCommand && report.command == BambuCommand::Other,
          "another command is Other");
    CHECK(parse(printMsg("\"command\":\"push_status_extra\"")) && report.command == BambuCommand::Other &&
          parse(printMsg("\"command\":\"push_statu\"")) && report.command == BambuCommand::Other &&
          parse(printMsg("\"command\":\"PUSH_STATUS\"")) && report.command == BambuCommand::Other &&
          parse(printMsg("\"command\":\"\"")) && report.command == BambuCommand::Other,
          "commands are matched whole and exactly");
    CHECK(parse(printMsg("\"command\":\"project_file" + std::string(2000, 'x') + "\"")) && report.hasCommand &&
          report.command == BambuCommand::Other,
          "a command too long for the buffer is Other");
    CHECK(parse(printMsg("\"command\":7")) && !report.hasCommand && report.command == BambuCommand::None &&
          report.fieldsRejected == 1,
          "a command that is not a string is rejected");

    const struct { const char* text; BambuGcodeState state; } states[] = {
        {"IDLE", BambuGcodeState::Idle},       {"PREPARE", BambuGcodeState::Prepare},
        {"RUNNING", BambuGcodeState::Running}, {"PAUSE", BambuGcodeState::Pause},
        {"FINISH", BambuGcodeState::Finish},   {"FAILED", BambuGcodeState::Failed},
        {"SLICING", BambuGcodeState::Unknown}, {"running", BambuGcodeState::Unknown},
        {"RUNNING ", BambuGcodeState::Unknown}, {"", BambuGcodeState::Unknown},
        {"FINISHED", BambuGcodeState::Unknown}, {"IDL", BambuGcodeState::Unknown},
    };
    for (const auto& s : states) {
        CHECK(parse(printMsg(std::string("\"gcode_state\":\"") + s.text + "\"")) && report.hasGcodeState &&
              report.gcodeState == s.state && report.fieldsRejected == 0,
              (std::string("gcode_state \"") + s.text + "\"").c_str());
    }
    CHECK(parse(printMsg("\"gcode_state\":\"RUNNING" + std::string(2000, ' ') + "\"")) && report.hasGcodeState &&
          report.gcodeState == BambuGcodeState::Unknown,
          "a gcode_state too long for the buffer is unknown");
    CHECK(parse(printMsg("\"gcode_state\":null")) && !report.hasGcodeState && report.fieldsRejected == 1,
          "a gcode_state that is not a string is rejected");

    CHECK(parse(printMsg("\"layer_num\":13,\"total_layer_num\":215,\"mc_percent\":12")) && report.layerNum == 13 &&
          report.totalLayers == 215 && report.percent == 12 && report.hasLayerNum && report.hasTotalLayers && report.hasPercent,
          "the three numbers");
    CHECK(parse(printMsg("\"layer_num\":13")) && report.hasLayerNum && !report.hasTotalLayers && !report.hasPercent &&
          !report.hasCommand && !report.hasGcodeState && !report.hasSubtaskName && !report.hasSourceId,
          "a partial message flags only what it carried");
    CHECK(parse(printMsg("\"total_layer_num\":9")) && !report.hasLayerNum && report.hasTotalLayers && !report.hasPercent,
          "total_layer_num alone");
    CHECK(parse(printMsg("\"mc_percent\":9")) && !report.hasLayerNum && !report.hasTotalLayers && report.hasPercent,
          "mc_percent alone");
    CHECK(parse(printMsg("\"percent\":50,\"layer\":3,\"layer_nums\":4")) && !report.hasPercent && !report.hasLayerNum,
          "look-alike keys are not read");
    CHECK(parse(printMsg("\"layer_num\":1,\"layer_num\":2")) && report.layerNum == 2, "a repeated field: the last one counts");

    CHECK(parse(printMsg("\"subtask_name\":\"Benchy \\u00e9\"")) && report.hasSubtaskName &&
          strcmp(report.subtaskName, "Benchy \xC3\xA9") == 0 && !report.subtaskNameTruncated,
          "subtask_name with an escape");
    const std::string fits(BambuReport::SUBTASK_NAME_MAX - 1, 'n');
    CHECK(parse(printMsg("\"subtask_name\":\"" + fits + "\"")) && report.subtaskName == fits && !report.subtaskNameTruncated,
          "a subtask_name that just fits");
    CHECK(parse(printMsg("\"subtask_name\":\"" + fits + "X\"")) && report.usable() && report.hasSubtaskName &&
          report.subtaskName == fits && report.subtaskNameTruncated,
          "a longer one is cut and flagged, and the report stays usable");
    const std::string wide = std::string(BambuReport::SUBTASK_NAME_MAX - 2, 'n') + "\xE6\x89\x93";
    CHECK(parse(printMsg("\"subtask_name\":\"" + wide + "\"")) && report.subtaskNameTruncated &&
          report.subtaskName == std::string(BambuReport::SUBTASK_NAME_MAX - 2, 'n'),
          "the cut never splits a character");
    CHECK(parse(printMsg("\"subtask_name\":\"" + std::string(3000, 'n') + "\"")) && report.subtaskNameTruncated &&
          strlen(report.subtaskName) == BambuReport::SUBTASK_NAME_MAX - 1,
          "a subtask_name longer than the scan buffer");
    CHECK(parse(printMsg("\"subtask_name\":5")) && !report.hasSubtaskName && report.fieldsRejected == 1,
          "a subtask_name that is not a string is rejected");
    CHECK(parse(printMsg("\"subtask_name\":\"A long name\",\"subtask_name\":\"Ab\"")) && strcmp(report.subtaskName, "Ab") == 0,
          "a repeated text field: the shorter second value ends where it ends");
}

static bool intIs(const std::string& json, int32_t expected) {
    return parse(printMsg("\"layer_num\":" + json)) && report.hasLayerNum && report.layerNum == expected &&
           report.fieldsRejected == 0;
}

static bool intRejected(const std::string& json) {
    return parse(printMsg("\"layer_num\":" + json)) && !report.hasLayerNum && report.layerNum == 0 &&
           report.fieldsRejected == 1;
}

static void testIntegers() {
    CHECK(intIs("0", 0) && intIs("13", 13) && intIs("-1", -1) && intIs("-0", 0),
          "plain whole numbers");
    CHECK(intIs("\"13\"", 13) && intIs("\"-1\"", -1) && intIs("\"0\"", 0) && intIs("\"007\"", 7),
          "the same numbers written as strings, as the printer sometimes does");
    CHECK(intIs("2147483647", 2147483647) && intIs("-2147483648", INT32_MIN) && intIs("\"2147483647\"", 2147483647),
          "the ends of the range");
    CHECK(intRejected("2147483648") && intRejected("-2147483649") && intRejected("99999999999999999999") &&
          intRejected("\"99999999999999999999999999999999999999\""),
          "numbers past the range are rejected, not wrapped");
    CHECK(intRejected("13.0") && intRejected("1.5") && intRejected("1e2") && intRejected("-1.0"),
          "fractions and exponents are rejected");
    CHECK(intRejected("\"\"") && intRejected("\"-\"") && intRejected("\"abc\"") && intRejected("\"12a\"") &&
          intRejected("\" 12\"") && intRejected("\"+12\"") && intRejected("\"1-2\"") && intRejected("\"12 \"") &&
          intRejected("\"0x10\"") && intRejected("\"1:\"") && intRejected("\"1/\""),
          "strings that are not whole numbers are rejected");
    CHECK(intRejected("true") && intRejected("false") && intRejected("null"), "literals are rejected");
    CHECK(intRejected("\"" + std::string(2000, '1') + "\"") && intRejected(std::string(2000, '1')) &&
          intRejected("\"" + std::string(2000, '0') + "\"") && intRejected("\"" + std::string(2000, '0') + "7\""),
          "digits beyond the scan buffer are rejected, zeros included");
    CHECK(parse(printMsg("\"layer_num\":5,\"layer_num\":\"x\"")) && !report.hasLayerNum && report.fieldsRejected == 1,
          "a bad repeat takes the flag away again");
}

static std::string deviceMsg(const std::string& extruder) { return printMsg("\"device\":{" + extruder + "}"); }

static void testSource() {
    CHECK(parse(deviceMsg("\"extruder\":{\"info\":[{\"id\":0,\"snow\":8451,\"spre\":1,\"star\":2}],\"state\":1}")) &&
          report.hasSourceId && report.sourceId == 8451,
          "snow of the first extruder");
    const BambuSlot s = BambuTray::fromSourceId(report.sourceId);
    CHECK(s.valid && s.ams == 33 && s.slot == 3, "8451 decodes to unit 33 slot 3");
    CHECK(parse(deviceMsg("\"extruder\":{\"info\":[{\"snow\":65535}]}")) && report.hasSourceId && report.sourceId == 65535 &&
          !BambuTray::fromSourceId(report.sourceId).valid,
          "65535 is kept and decodes to nothing");
    CHECK(parse(deviceMsg("\"extruder\":{\"info\":[{\"snow\":2},{\"snow\":8451}]}")) && report.sourceId == 2,
          "a second extruder is not read");
    CHECK(parse(deviceMsg("\"extruder\":{\"info\":[{\"hnow\":0},{\"snow\":8451}]}")) && !report.hasSourceId,
          "the second extruder alone gives no source");
    CHECK(parse(deviceMsg("\"nozzle\":{\"info\":[{\"snow\":7}]},\"extruder\":{\"info\":[{\"snow\":2}]},\"zz\":{\"info\":[{\"snow\":9}]}")) &&
          report.sourceId == 2,
          "snow under any other device part is not read");
    CHECK(parse(deviceMsg("\"extruder\":{\"snow\":4,\"info\":{\"snow\":5},\"zz\":[{\"snow\":6}],\"state\":[{\"snow\":7}]}")) &&
          !report.hasSourceId,
          "snow at the wrong place under extruder is not read");
    CHECK(parse(deviceMsg("\"extruder\":{\"info\":[{\"snow\":{\"snow\":5},\"zz\":{\"snow\":6}}]}")) && !report.hasSourceId,
          "nor one level too deep");
    CHECK(parse(printMsg("\"extruder\":{\"info\":[{\"snow\":5}]},\"zz\":{\"extruder\":{\"info\":[{\"snow\":5}]}}")) &&
          !report.hasSourceId,
          "extruder outside device is not read");
    CHECK(parse(deviceMsg("\"extruder\":{\"info\":[{\"snow\":\"8451\"}]}")) && report.hasSourceId && report.sourceId == 8451,
          "snow written as a string");
    CHECK(parse(deviceMsg("\"extruder\":{\"info\":[{\"snow\":0}]}")) && report.hasSourceId && report.sourceId == 0,
          "source 0 is a source: unit 0 slot 0");
    CHECK(parse(deviceMsg("\"extruder\":{\"info\":[{\"snow\":-1}]}")) && !report.hasSourceId && report.sourceId == 0 &&
          report.fieldsRejected == 1,
          "a negative snow is rejected");
    CHECK(parse(deviceMsg("\"extruder\":{\"info\":[{\"snow\":null}]}")) && !report.hasSourceId && report.fieldsRejected == 1,
          "a snow that is not a number is rejected");
}

static const BambuReportSlot& slot(size_t unit, size_t at) { return report.units[unit].slots[at]; }

static void testUnitsAndSlots() {
    CHECK(parse(amsMsg("{\"id\":\"1\",\"tray\":[{\"id\":\"2\",\"tray_type\":\"PETG\",\"tray_color\":\"0A1b2C3d\","
                       "\"tray_info_idx\":\"GFG99\",\"state\":11,\"remain\":40}]}")) &&
          report.unitCount == 1 && report.units[0].id == 1 && report.units[0].slotCount == 1 &&
          slotIs(slot(0, 0), 2, "PETG", 0x0A1B2C3D, "GFG99", 11, 40),
          "one unit with one slot; the slot's place is its id, not its position");
    CHECK(parse(amsMsg("{\"tray\":[{\"remain\":40,\"state\":11,\"tray_color\":\"0A1B2C3D\",\"tray_type\":\"PETG\",\"id\":\"2\"}],\"id\":\"1\"}")) &&
          report.unitCount == 1 && report.units[0].id == 1 && report.units[0].slotCount == 1 &&
          slotIs(slot(0, 0), 2, "PETG", 0x0A1B2C3D, "", 11, 40),
          "the ids may come last");
    CHECK(parse(amsMsg("{\"id\":0,\"tray\":[{\"id\":1,\"tray_type\":\"PLA\"}]}")) && report.units[0].id == 0 &&
          report.units[0].slotCount == 1 && slot(0, 0).index == 1 && slot(0, 0).loaded,
          "ids written as numbers");
    CHECK(parse(amsMsg("{\"id\":\"255\",\"tray\":[{\"id\":\"255\"}]},{\"id\":\"0\",\"tray\":[{\"id\":\"0\"}]}")) &&
          report.unitCount == 2 && report.units[0].id == 255 && report.units[0].slotCount == 1 && slot(0, 0).index == 255 &&
          report.units[1].id == 0 && report.units[1].slotCount == 1 && slot(1, 0).index == 0 && report.slotsDropped == 0 &&
          report.unitsDropped == 0 && report.fieldsRejected == 0,
          "ids from 0 to 255");

    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"0\",\"tray_type\":\"\"},{\"id\":\"1\"},{\"id\":\"2\",\"state\":3},"
                       "{\"id\":\"3\",\"tray_type\":\"PLA\"},{\"id\":\"4\",\"tray_type\":null,\"tray_color\":\"FF0000FF\"}]}")) &&
          report.units[0].slotCount == 5 && !slot(0, 0).loaded && !slot(0, 1).loaded && !slot(0, 2).loaded &&
          slot(0, 3).loaded && !slot(0, 4).loaded && report.fieldsRejected == 1,
          "a slot holds filament only with a tray_type that is a non-empty string");
    CHECK(!slot(0, 3).hasColor && !slot(0, 3).hasState && !slot(0, 3).hasRemain && slot(0, 4).hasColor &&
          slot(0, 2).hasState && slot(0, 2).state == 3 && !slot(0, 2).hasRemain,
          "each slot flags the fields it carried");
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"0\",\"tray_type\":\"PLA\"},{\"id\":\"1\"}]}")) && slot(0, 0).loaded &&
          !slot(0, 1).loaded && slot(0, 1).type[0] == '\0' && slot(0, 1).color == 0,
          "a slot starts clean: nothing of the slot before leaks into it");

    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"0\",\"tray_type\":\"PLA-CF-LONG-NAME-HERE\"}]}")) && slot(0, 0).loaded &&
          strcmp(slot(0, 0).type, "PLA-CF-LONG-NAM") == 0 && slot(0, 0).typeTruncated,
          "a long tray_type is cut and flagged");
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"0\",\"tray_type\":\"PLA-CF-123456789\",\"tray_info_idx\":\"GFSNL04-and-more\"}]}")) &&
          strcmp(slot(0, 0).type, "PLA-CF-12345678") == 0 && slot(0, 0).typeTruncated &&
          strcmp(slot(0, 0).infoIdx, "GFSNL04-and") == 0,
          "one byte too long is cut as well; tray_info_idx is cut the same way");
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"0\",\"tray_type\":\"PLA-CF-1234567\",\"tray_info_idx\":\"P1234567890\"}]}")) &&
          strcmp(slot(0, 0).type, "PLA-CF-1234567") == 0 && !slot(0, 0).typeTruncated &&
          strcmp(slot(0, 0).infoIdx, "P1234567890") == 0,
          "names that just fit are whole");

    for (const char* color : {"\"FF00FF\"", "\"FF00FF000\"", "\"GG00FF00\"", "\"FF00FF0 \"", "\"\"", "4278190335", "null"}) {
        CHECK(parse(amsMsg(std::string("{\"id\":\"0\",\"tray\":[{\"id\":\"0\",\"tray_color\":") + color + "}]}")) &&
              report.units[0].slotCount == 1 && !slot(0, 0).hasColor && slot(0, 0).color == 0 && report.fieldsRejected == 1,
              (std::string("a tray_color that is not 8 hex digits is rejected: ") + color).c_str());
    }
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"0\",\"tray_color\":\"00000000\"},{\"id\":\"1\",\"tray_color\":\"ffffffff\"},"
                       "{\"id\":\"2\",\"tray_color\":\"89abCDEF\"}]}")) &&
          slot(0, 0).hasColor && slot(0, 0).color == 0 && slot(0, 1).color == 0xFFFFFFFF && slot(0, 2).color == 0x89ABCDEF,
          "colours at the ends of the range and in either case");
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"0\",\"state\":\"x\",\"remain\":1.5,\"tray_info_idx\":7}]}")) &&
          !slot(0, 0).hasState && !slot(0, 0).hasRemain && slot(0, 0).infoIdx[0] == '\0' && report.fieldsRejected == 3,
          "state, remain and tray_info_idx of the wrong kind are rejected");

    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"0\",\"cols\":[\"FF0000FF\"],\"zz\":{\"tray_type\":\"ABS\",\"id\":\"9\"}}],"
                       "\"dry_setting\":{\"id\":\"7\",\"tray_type\":\"ABS\"},\"zone\":[{\"id\":\"8\"}],\"info\":\"x\",\"state\":4}")) &&
          report.unitCount == 1 && report.units[0].id == 0 && report.units[0].slotCount == 1 && slot(0, 0).index == 0 &&
          !slot(0, 0).loaded && !slot(0, 0).hasState,
          "look-alike fields elsewhere in a unit or deeper in a slot are not read");
    CHECK(parse(printMsg("\"ams\":{\"tray_now\":\"3\",\"id\":\"5\",\"ams\":{\"id\":\"1\"},\"zz\":[{\"id\":\"2\",\"tray\":[{\"id\":\"0\"}]}]},"
                         "\"vir_slot\":[{\"id\":\"254\",\"tray_type\":\"PLA\"}],\"zz\":{\"ams\":[{\"id\":\"3\"}]}")) &&
          report.unitCount == 0 && report.unitsDropped == 0,
          "units are read from print.ams.ams[] only");
    CHECK(parse(amsMsg("{\"id\":\"0\",\"zz\":[{\"id\":\"1\",\"tray_type\":\"PLA\"}],\"tray\":{\"id\":\"2\",\"tray_type\":\"PLA\"}}")) &&
          report.unitCount == 1 && report.units[0].slotCount == 0,
          "slots are read from the unit's tray array only");
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"1\",\"tray_type\":\"PLA\"}]},"
                       "{\"id\":\"4\",\"tray\":{\"x\":{\"id\":\"2\",\"tray_type\":\"ABS\"}}}")) &&
          report.unitCount == 2 && report.units[0].id == 0 && report.units[0].slotCount == 1 && slot(0, 0).index == 1 &&
          strcmp(slot(0, 0).type, "PLA") == 0 && report.units[1].id == 4 && report.units[1].slotCount == 0 &&
          report.slotsDropped == 0,
          "a tray object in place of the tray array holds no slots");
    std::string nine;
    for (int s = 0; s < 9; s++) {
        nine += std::string(s ? "," : "") + "{\"id\":\"" + std::to_string(s) + "\",\"tray_type\":\"T" + std::to_string(s) +
                "\",\"tray_color\":\"AABBCCDD\",\"state\":1,\"remain\":2,\"tray_info_idx\":\"GFA00\"}";
    }
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[" + nine + "]},{\"id\":\"4\",\"tray\":{\"x\":{\"id\":\"2\",\"tray_type\":\"ABS\","
                       "\"tray_color\":\"11223344\",\"state\":5,\"remain\":6,\"tray_info_idx\":\"GFB99\"}}}")) &&
          report.unitCount == 2 && report.units[1].id == 4 && report.units[1].slotCount == 0 && report.units[0].slotCount == 9 &&
          slotIs(slot(0, 8), 8, "T8", 0xAABBCCDD, "GFA00", 1, 2) && slotIs(slot(0, 7), 7, "T7", 0xAABBCCDD, "GFA00", 1, 2),
          "and leaves the full unit before it as it was");
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"zz\":1},{\"id\":\"1\",\"bed_temp\":\"0\"}]}")) && report.units[0].slotCount == 1 &&
          slot(0, 0).index == 1 && report.slotsDropped == 1,
          "a slot object with fields but no id counts as dropped");
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"1\",\"tray_type\":{\"x\":\"ABS\"},\"state\":[5],\"tray_color\":[\"FF0000FF\"]},"
                       "{\"id\":[\"2\"],\"tray_type\":\"PLA\"}]}")) &&
          report.units[0].slotCount == 1 && slot(0, 0).index == 1 && !slot(0, 0).loaded && !slot(0, 0).hasState &&
          !slot(0, 0).hasColor && report.slotsDropped == 1 && report.fieldsRejected == 4,
          "a slot field that is an array or an object is not read, and is rejected");
    CHECK(parse(printMsg("\"ams\":{\"ams\":[{\"id\":\"0\",\"tray\":[{\"id\":\"1\"}]}],\"ams\":{\"x\":{\"id\":\"7\"}}}")) &&
          report.unitCount == 0 && report.unitsDropped == 0 && report.fieldsRejected == 1,
          "a unit list that is an object holds no units, clears a real one before it and is rejected");
    CHECK(parse(amsMsg("\"0\",7,[{\"id\":\"1\"}],{\"id\":\"2\"}")) && report.unitCount == 1 && report.units[0].id == 2,
          "elements of the unit list that are not objects are passed over");
}

static void testSlotFlags() {
    const struct { const char* fields; bool hasType; bool loaded; bool bare; } cases[] = {
        {"\"id\":\"1\"", false, false, true},
        {"\"id\":\"1\",\"state\":0", false, false, true},
        {"\"id\":\"1\",\"state\":0,\"print_status\":0,\"zz\":\"x\"", false, false, true},
        {"\"id\":\"1\",\"remain\":89", false, false, false},
        {"\"id\":\"1\",\"tray_color\":\"112233FF\"", false, false, false},
        {"\"id\":\"1\",\"tray_info_idx\":\"GFA00\"", false, false, false},
        {"\"id\":\"1\",\"tray_info_idx\":\"\"", false, false, false},
        {"\"id\":\"1\",\"tray_type\":\"\"", true, false, false},
        {"\"id\":\"1\",\"tray_type\":\"PLA\"", true, true, false},
        {"\"id\":\"1\",\"tray_type\":\"PLA\",\"tray_type\":\"\"", true, false, false},
    };
    for (const auto& c : cases) {
        CHECK(parse(amsMsg(std::string("{\"id\":\"0\",\"tray\":[{") + c.fields + "}]}")) && report.units[0].slotCount == 1 &&
              slot(0, 0).hasType == c.hasType && slot(0, 0).loaded == c.loaded && slot(0, 0).bare() == c.bare &&
              report.fieldsRejected == 0,
              (std::string("what a slot says about itself: {") + c.fields + "}").c_str());
    }
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"1\",\"tray_type\":\"PLA\",\"tray_type\":null,\"tray_info_idx\":\"GFA00\",\"tray_info_idx\":7,"
                       "\"tray_color\":\"112233FF\",\"tray_color\":7,\"remain\":5,\"remain\":\"x\"}]}")) &&
          !slot(0, 0).hasType && !slot(0, 0).loaded && !slot(0, 0).hasInfoIdx && !slot(0, 0).hasColor && !slot(0, 0).hasRemain &&
          !slot(0, 0).bare() && report.fieldsRejected == 4,
          "a field that was rejected the second time counts as not said, and the slot is not bare");
    for (const char* field : {"\"remain\":null", "\"tray_type\":5", "\"tray_color\":\"zz\"", "\"tray_info_idx\":[]",
                              "\"state\":null", "\"remain\":{}"}) {
        CHECK(parse(amsMsg(std::string("{\"id\":\"0\",\"tray\":[{\"id\":\"1\",") + field + "}]}")) &&
              report.units[0].slotCount == 1 && !slot(0, 0).bare() && report.fieldsRejected == 1,
              (std::string("a slot with a field it could not read is not bare: ") + field).c_str());
    }
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"1\",\"state\":null,\"state\":3,\"remain\":\"x\",\"remain\":5,\"remain\":null,\"remain\":2}]}")) &&
          slot(0, 0).hasState && slot(0, 0).hasRemain && slot(0, 0).remain == 2 &&
          parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"1\",\"state\":null,\"state\":3}]}")) && slot(0, 0).bare(),
          "a field read well the last time counts as read: a state that came good leaves the slot bare");
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"1\",\"remain\":null},{\"id\":\"2\"}]}")) &&
          !slot(0, 0).bare() && slot(0, 1).bare(),
          "a rejected field marks its own slot only");
}

static void testDroppedUnitsAndSlots() {
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"tray_type\":\"PLA\",\"state\":1},{\"id\":\"1\",\"tray_type\":\"ABS\"},{\"state\":2}]}")) &&
          report.unitCount == 1 && report.units[0].slotCount == 1 && slot(0, 0).index == 1 &&
          strcmp(slot(0, 0).type, "ABS") == 0 && !slot(0, 0).hasState && report.slotsDropped == 2,
          "a slot without an id is dropped and counted, wherever it stands");
    for (const char* id : {"\"256\"", "\"-1\"", "\"x\"", "\"\"", "null", "1.5", "300"}) {
        CHECK(parse(amsMsg(std::string("{\"id\":\"0\",\"tray\":[{\"id\":") + id + ",\"tray_type\":\"PLA\"},{\"id\":\"1\"}]}")) &&
              report.units[0].slotCount == 1 && slot(0, 0).index == 1 && !slot(0, 0).loaded && report.slotsDropped == 1 &&
              report.fieldsRejected == 1,
              (std::string("a slot whose id is not 0 to 255 is dropped: ") + id).c_str());
    }
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"1\",\"tray_type\":\"PLA\"},{\"id\":\"2\"},{\"id\":\"1\",\"tray_type\":\"ABS\"},{\"id\":\"3\"}]}")) &&
          report.units[0].slotCount == 3 && slot(0, 0).index == 1 && strcmp(slot(0, 0).type, "PLA") == 0 &&
          slot(0, 1).index == 2 && slot(0, 2).index == 3 && report.slotsDropped == 1,
          "a second slot with an id already seen in the unit is dropped");
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"1\"}]},{\"id\":\"1\",\"tray\":[{\"id\":\"1\"}]}")) &&
          report.unitCount == 2 && report.units[1].slotCount == 1 && report.slotsDropped == 0,
          "the same slot id in another unit is another slot");
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"1\",\"tray_type\":\"PLA\"},{\"id\":\"1\",\"tray_type\":\"ABS\"}]},"
                       "{\"id\":\"0\",\"tray\":[{\"id\":\"2\"}]}")) &&
          report.unitCount == 1 && report.units[0].slotCount == 1 && strcmp(slot(0, 0).type, "PLA") == 0 &&
          report.slotsDropped == 1 && report.unitsDropped == 1,
          "a repeated id right after the first one is dropped as well, for slots and for units");
    CHECK(parse(amsMsg("{\"tray\":[{\"id\":\"0\"}]}")) && report.unitCount == 0 && report.unitsDropped == 1 &&
          parse(printMsg("\"layer_num\":1")) && report.unitCount == 0 && report.unitsDropped == 0 &&
          parse(amsMsg("{\"tray\":[{\"id\":\"0\"}]}")) && parse(amsMsg("{\"id\":\"3\"}")) && report.unitCount == 1 &&
          report.units[0].id == 3 && report.unitsDropped == 0,
          "a unit dropped in one message costs the next message nothing");

    CHECK(parse(amsMsg("{\"tray\":[{\"id\":\"0\",\"tray_type\":\"PLA\"}]},{\"id\":\"4\",\"tray\":[{\"id\":\"1\"}]},{\"humidity\":\"5\"}")) &&
          report.unitCount == 1 && report.units[0].id == 4 && report.units[0].slotCount == 1 && slot(0, 0).index == 1 &&
          !slot(0, 0).loaded && report.unitsDropped == 1,
          "a unit without an id is dropped with its slots, and the next one takes its place clean");
    for (const char* id : {"\"256\"", "\"-1\"", "\"a\"", "true", "[0]"}) {
        CHECK(parse(amsMsg(std::string("{\"id\":") + id + ",\"tray\":[{\"id\":\"0\"}]},{\"id\":\"1\"}")) &&
              report.unitCount == 1 && report.units[0].id == 1 && report.unitsDropped == 1 && report.fieldsRejected == 1,
              (std::string("a unit whose id is not 0 to 255 is dropped: ") + id).c_str());
    }
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"0\"}]},{\"id\":\"1\"},{\"id\":\"0\",\"tray\":[{\"id\":\"5\"}]},{\"id\":\"2\"}")) &&
          report.unitCount == 3 && report.units[0].id == 0 && report.units[0].slotCount == 1 && slot(0, 0).index == 0 &&
          report.units[1].id == 1 && report.units[2].id == 2 && report.unitsDropped == 1,
          "a second unit with an id already seen is dropped");

    std::string units;
    for (int u = 0; u < 9; u++) {
        units += std::string(u ? "," : "") + "{\"id\":\"" + std::to_string(u) + "\",\"tray\":[";
        for (int s = 0; s < 12; s++) {
            units += std::string(s ? "," : "") + "{\"id\":\"" + std::to_string(s) + "\",\"tray_type\":\"T" + std::to_string(u * 12 + s) + "\"}";
        }
        units += "]}";
    }
    CHECK(parse(amsMsg(units)) && report.unitCount == BambuReport::MAX_UNITS && report.unitsDropped == 3,
          "units past the capacity are counted and dropped");
    bool full = true;
    for (size_t u = 0; u < BambuReport::MAX_UNITS; u++) {
        full = full && report.units[u].id == u && report.units[u].slotCount == BambuReportUnit::MAX_SLOTS;
        for (size_t s = 0; s < BambuReportUnit::MAX_SLOTS; s++) {
            full = full && slot(u, s).index == s && slot(u, s).type == "T" + std::to_string(u * 12 + s);
        }
    }
    CHECK(full, "the units and slots within the capacity are all there, in order");
    CHECK(report.slotsDropped == BambuReport::MAX_UNITS * 3, "slots past the capacity are counted for the units that were kept");
    CHECK(report.usable() && sameInChunks(amsMsg(units)), "a report over capacity is still usable, in any chunking");

    std::string many = "{\"id\":\"0\",\"tray\":[";
    for (int s = 0; s < 70000; s++) many += std::string(s ? "," : "") + "{\"id\":\"" + std::to_string(s % 200) + "\"}";
    many += "]}";
    for (int u = 1; u < 300; u++) many += ",{\"id\":\"" + std::to_string(u % 250) + "\"}";
    CHECK(parse(amsMsg(many)) && report.unitCount == BambuReport::MAX_UNITS &&
          report.units[0].slotCount == BambuReportUnit::MAX_SLOTS && report.unitsDropped == 294,
          "tens of thousands of slots and hundreds of units stay inside the arrays");
}

static bool mapIs(std::initializer_list<int> pairs) {
    const BambuProject& p = report.project;
    if (p.filamentCount * 2u != pairs.size()) return false;
    size_t i = 0;
    for (auto it = pairs.begin(); it != pairs.end(); i++) {
        const int ams = *it++;
        const int slotIndex = *it++;
        const BambuSlot& s = p.filamentSlots[i];
        if (ams < 0 ? s.valid : !(s.valid && s.ams == ams && s.slot == slotIndex)) return false;
    }
    return true;
}

static std::string pair(int ams, int slotId) {
    return "{\"ams_id\":" + std::to_string(ams) + ",\"slot_id\":" + std::to_string(slotId) + "}";
}

static void testFilamentMap() {
    CHECK(parse(printMsg("\"ams_mapping\":[40,-1,-1,2,5,254,255,16,36,37,43,44]")) &&
          mapIs({33, 3, -1, 0, -1, 0, 0, 2, 1, 1, 254, 0, 255, 0, -1, 0, -1, 0, 33, 0, 33, 6, -1, 0}),
          "ams_mapping alone is used: flat indexes decoded by BambuTray");
    CHECK(parse(printMsg("\"ams_mapping2\":[" + pair(33, 3) + "," + pair(255, 255) + "," + pair(0, 2) + "," + pair(254, 0) + "," +
                         pair(1, 4) + "," + pair(33, 7) + "," + pair(255, 0) + "]")) &&
          mapIs({33, 3, -1, 0, 0, 2, 254, 0, -1, 0, -1, 0, 255, 0}),
          "ams_mapping2 alone: unit and slot, 255 and 255 for unused, impossible slots invalid, both external spools");
    CHECK(parse(printMsg("\"ams_mapping2\":[" + pair(-65536, 0) + "," + pair(0, -65535) + "," + pair(-65535, -65536) + "]")) &&
          mapIs({-1, 0, -1, 0, -1, 0}),
          "large negative ids are unused too");
    CHECK(parse(printMsg("\"ams_mapping\":[0,1,2],\"ams_mapping2\":[" + pair(1, 3) + "," + pair(255, 255) + "]")) &&
          mapIs({1, 3, -1, 0}),
          "ams_mapping2 wins when both are there, also in length");
    CHECK(parse(printMsg("\"ams_mapping2\":[" + pair(1, 3) + "],\"ams_mapping\":[0,1,2]")) && mapIs({1, 3}),
          "in either order");
    CHECK(parse(printMsg("\"ams_mapping\":[4,5],\"ams_mapping2\":[]")) && mapIs({1, 0, 1, 1}),
          "an empty ams_mapping2 falls back to ams_mapping");
    CHECK(parse(printMsg("\"ams_mapping\":[4],\"ams_mapping2\":[7,8,9]")) && mapIs({1, 0}),
          "an ams_mapping2 without objects falls back as well");
    CHECK(parse(printMsg("\"ams_mapping\":[],\"use_ams\":false")) && mapIs({}) && report.project.hasUseAms && !report.project.useAms,
          "no filaments at all");

    CHECK(parse(printMsg("\"ams_mapping2\":[{\"slot_id\":2,\"ams_id\":0},{\"ams_id\":1},{\"slot_id\":1},{},{\"ams_id\":\"0\",\"slot_id\":\"3\"},{\"ams_id\":0,\"slot_id\":0,\"zz\":1,\"id\":2}]")) &&
          mapIs({0, 2, -1, 0, -1, 0, -1, 0, 0, 3, 0, 0}),
          "half a pair or an empty object is an unused filament; numbers may be strings");
    CHECK(parse(printMsg("\"ams_mapping2\":[{\"ams_id\":0,\"slot_id\":256},{\"ams_id\":256,\"slot_id\":0},{\"ams_id\":-1,\"slot_id\":0},"
                         "{\"ams_id\":0,\"slot_id\":-1},{\"ams_id\":0,\"slot_id\":null},{\"ams_id\":65536,\"slot_id\":0},{\"ams_id\":0,\"slot_id\":65538}]")) &&
          mapIs({-1, 0, -1, 0, -1, 0, -1, 0, -1, 0, -1, 0, -1, 0}) && report.fieldsRejected == 1,
          "ids outside 0 to 255 are unused, never wrapped into a real tray");
    CHECK(parse(printMsg("\"ams_mapping2\":[{\"ams_id\":0,\"slot_id\":1,\"zz\":{\"ams_id\":1,\"slot_id\":2}},{\"ams_id\":[1],\"slot_id\":{\"slot_id\":3}}]")) &&
          mapIs({0, 1, -1, 0}) && report.fieldsRejected == 2,
          "ids deeper inside an entry are not read; an id that is an array or an object is rejected");
    CHECK(parse(printMsg("\"ams_mapping\":[\"2\",null,1.5,[3],{\"a\":4},6,\"x\"]")) &&
          mapIs({0, 2, -1, 0, -1, 0, -1, 0, -1, 0, 1, 2, -1, 0}) && report.fieldsRejected == 5,
          "flat entries of the wrong kind are unused and keep their place");
    CHECK(parse(printMsg("\"ams_mapping\":{\"0\":1},\"zz\":{\"ams_mapping\":[1]},\"ams\":{\"ams_mapping\":[2]}")) && mapIs({}),
          "ams_mapping somewhere else or not an array is not read");
    CHECK(parse(printMsg("\"zz\":{\"ams_mapping2\":[" + pair(0, 1) + "]},\"ams_mapping2\":{\"a\":" + pair(0, 2) + "}")) && mapIs({}),
          "the same for ams_mapping2");
    CHECK(parse(printMsg("\"zz\":[" + pair(0, 1) + "],\"vir_slot\":[" + pair(0, 3) + "]")) && mapIs({}) &&
          parse(printMsg("\"ams_mapping\":[" + pair(0, 2) + "]")) && mapIs({-1, 0}) && report.fieldsRejected == 1,
          "pairs in any other list are not a filament map; in ams_mapping a pair is an entry of the wrong kind");

    std::string flat = "\"ams_mapping\":[";
    std::string pairs = "\"ams_mapping2\":[";
    for (int i = 0; i < 40; i++) {
        flat += std::string(i ? "," : "") + std::to_string(i % 4);
        pairs += std::string(i ? "," : "") + pair(1, i % 4);
    }
    CHECK(parse(printMsg(flat + "]")) && report.project.filamentCount == 32 && report.filamentsDropped == 8 &&
          report.project.filamentSlots[31].valid && report.project.filamentSlots[31].slot == 3 && report.usable(),
          "flat entries past 32 filaments are counted and dropped");
    CHECK(parse(printMsg(pairs + "]")) && report.project.filamentCount == 32 && report.filamentsDropped == 8 &&
          report.project.filamentSlots[31].ams == 1 && report.project.filamentSlots[31].slot == 3,
          "pairs past 32 filaments as well");
    CHECK(parse(printMsg(pairs + "]," + flat + ",0,0]")) && report.project.filamentCount == 32 && report.filamentsDropped == 8 &&
          report.project.filamentSlots[0].ams == 1,
          "the dropped count is that of the list that was used");
    CHECK(sameInChunks(printMsg(pairs + "]," + flat + "]")), "the filament map is the same in any chunking");

    const std::string threePairs = "\"ams_mapping\":[1,2,3],\"ams_mapping2\":[" + pair(1, 1) + "," + pair(1, 2) + "," + pair(1, 3) + "]";
    CHECK(parse(printMsg(threePairs)) && parse(printMsg("\"ams_mapping\":[[9],[9],1]")) && mapIs({-1, 0, -1, 0, 0, 1}) &&
          parse(printMsg(threePairs)) &&
          parse(printMsg("\"ams_mapping2\":[{\"ams_id\":[1]},{\"slot_id\":1},{\"ams_id\":1}]")) && mapIs({-1, 0, -1, 0, -1, 0}),
          "nothing of the message before shows through gaps in the next one");
}

static void testRepeatedLists() {
    CHECK(parse(printMsg("\"ams_mapping\":[0,1],\"ams_mapping\":[2]")) && mapIs({0, 2}),
          "a second ams_mapping replaces the first: nothing of [0,1] is left");
    CHECK(parse(printMsg("\"ams_mapping\":[0,1,2],\"ams_mapping\":[]")) && mapIs({}) &&
          parse(printMsg("\"ams_mapping\":[0,1,2],\"ams_mapping\":[[9],[9],[9],5]")) && mapIs({-1, 0, -1, 0, -1, 0, 1, 1}) &&
          parse(printMsg("\"ams_mapping\":[0,1,2],\"ams_mapping\":{\"0\":7}")) && mapIs({}) && report.fieldsRejected == 1 &&
          parse(printMsg("\"ams_mapping2\":[" + pair(1, 1) + "],\"ams_mapping2\":null")) && mapIs({}) && report.fieldsRejected == 1,
          "also when the second one is empty or starts with something else; one that is no array clears it and is rejected");
    CHECK(parse(printMsg("\"ams_mapping\":[0,1,[9],3]")) && mapIs({0, 0, 0, 1, -1, 0, 0, 3}) &&
          parse(printMsg("\"ams_mapping\":[0,1,[9]]")) && mapIs({0, 0, 0, 1, -1, 0}) &&
          parse("{\"print\":{\"ams_mapping\":[0,1],\"ams_mapping2\":[" + pair(1, 1) + "],\"zz\":{\"ams_mapping\":[],\"ams_mapping2\":[]}},"
                "\"system\":{\"ams_mapping\":[],\"ams_mapping2\":[]}}") && mapIs({1, 1}) &&
          parse("{\"print\":{\"ams_mapping\":[0,1]},\"system\":{\"ams_mapping\":[]}}") && mapIs({0, 0, 0, 1}),
          "an array inside the list, or a list of the same name somewhere else, replaces nothing");
    CHECK(parse(printMsg("\"ams_mapping2\":[" + pair(1, 1) + "],\"zz\":[1],\"hms\":[]")) && mapIs({1, 1}) &&
          parse(printMsg("\"ams_mapping\":[4],\"zz\":[1],\"hms\":[]")) && mapIs({1, 0}),
          "nor does any other array next to the list");
    CHECK(parse(printMsg("\"ams_mapping2\":[" + pair(1, 1) + "," + pair(1, 2) + "],\"ams_mapping2\":[{\"ams_id\":0}]")) && mapIs({-1, 0}) &&
          parse(printMsg("\"ams_mapping2\":[" + pair(1, 1) + "," + pair(1, 2) + "],\"ams_mapping2\":[{\"slot_id\":3}," + pair(0, 2) + "]")) &&
          mapIs({-1, 0, 0, 2}),
          "a second ams_mapping2 replaces the first: no half of an old pair joins a new one");
    CHECK(parse(printMsg("\"ams_mapping\":[4,5],\"ams_mapping2\":[" + pair(1, 1) + "],\"ams_mapping2\":[]")) && mapIs({1, 0, 1, 1}) &&
          parse(printMsg("\"ams_mapping2\":[" + pair(1, 1) + "],\"ams_mapping\":[4,5],\"ams_mapping2\":[" + pair(0, 3) + "],\"ams_mapping\":[6]")) &&
          mapIs({0, 3}),
          "an emptied ams_mapping2 falls back to ams_mapping; each list is replaced on its own");

    CHECK(parse(printMsg("\"ams\":{\"ams\":[{\"id\":\"0\",\"tray\":[{\"id\":\"0\",\"tray_type\":\"PLA\"}]},{\"id\":\"2\"}],"
                         "\"ams\":[{\"id\":\"1\"}]}")) &&
          report.unitCount == 1 && report.units[0].id == 1 && report.units[0].slotCount == 0 && report.unitsDropped == 0,
          "a second unit list replaces the first: no tray of unit 0 turns up under unit 1");
    CHECK(parse(printMsg("\"ams\":{\"ams\":[{\"id\":\"0\"},{\"id\":\"1\"}],\"ams\":[]}")) && report.unitCount == 0 &&
          parse(printMsg("\"ams\":{\"ams\":[{\"tray\":[{\"id\":\"0\"}]}],\"ams\":[{\"id\":\"1\"}]}")) && report.unitCount == 1 &&
          report.units[0].id == 1 && report.unitsDropped == 1,
          "also an empty one; a unit without id in the first list is still counted as dropped");
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"0\",\"tray_type\":\"PLA\"},{\"id\":\"1\"}],\"tray\":[{\"id\":\"5\",\"remain\":3}]},"
                       "{\"id\":\"1\",\"tray\":[{\"id\":\"0\"}]}")) &&
          report.unitCount == 2 && report.units[0].slotCount == 1 && slot(0, 0).index == 5 && !slot(0, 0).loaded &&
          slot(0, 0).type[0] == '\0' && slot(0, 0).remain == 3 && report.units[1].slotCount == 1 && report.slotsDropped == 0,
          "a second tray list in a unit replaces the first");
    CHECK(parse(amsMsg("{\"tray\":[{\"id\":\"0\"},{\"id\":\"1\"}],\"tray\":[],\"id\":\"0\"}")) && report.unitCount == 1 &&
          report.units[0].slotCount == 0 &&
          parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"0\"}]},{\"id\":\"1\",\"tray\":[{\"id\":\"1\"}]}")) &&
          report.units[0].slotCount == 1 && report.units[1].slotCount == 1,
          "also an empty one, and the tray list of the next unit leaves the unit before it alone");
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"0\"}]},{\"tray\":[{\"id\":\"1\"},{\"id\":\"2\"}],\"id\":\"1\"}")) &&
          report.unitCount == 2 && report.units[0].slotCount == 1 && report.units[1].slotCount == 2,
          "also when the next unit names its trays before its id");
    CHECK(parse(printMsg("\"ams\":{\"ams\":[{\"id\":\"0\",\"tray\":[{\"id\":\"0\"}],\"zz\":[1],\"zone_info\":[{\"zone_slots\":[0]}]}],\"zz\":[1]},"
                         "\"zz\":{\"ams\":[2]},\"device\":{\"ams\":[3]}")) &&
          report.unitCount == 1 && report.units[0].id == 0 && report.units[0].slotCount == 1,
          "other arrays around the units and trays replace nothing");
    CHECK(parse(printMsg("\"ams\":{\"ams\":[{\"id\":\"0\",\"tray\":[{\"id\":\"0\"}]}],\"zz\":[{\"tray\":[]}]},\"zz\":{\"ams\":[{\"tray\":[]}]}")) &&
          report.unitCount == 1 && report.units[0].slotCount == 1 &&
          parse(printMsg("\"ams\":{\"ams\":[{\"id\":\"0\",\"tray\":[{\"id\":\"0\"}]}]},\"zz\":{\"ams\":[{\"tray\":[]}]}")) &&
          report.unitCount == 1 && report.units[0].slotCount == 1,
          "a tray list that belongs to no unit empties no unit");
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"0\",\"tray_type\":\"PLA\",\"tray_color\":\"112233FF\"}],\"tray\":[{\"id\":\"5\",\"remain\":3}]}")) &&
          report.unitCount == 1 && report.units[0].id == 0 && report.units[0].slotCount == 1 && slot(0, 0).index == 5 &&
          !slot(0, 0).hasType && !slot(0, 0).loaded && slot(0, 0).type[0] == '\0' && !slot(0, 0).hasColor && slot(0, 0).remain == 3 &&
          report.slotsDropped == 0,
          "a second tray list of one slot starts a new slot, not the one the first list ended on");
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"0\"},{\"state\":1}],\"tray\":[{\"id\":\"5\"}]}")) &&
          report.units[0].slotCount == 1 && slot(0, 0).index == 5 && report.slotsDropped == 1,
          "a slot without id at the end of the first list is dropped once, there");
    std::string nine;
    for (int s = 0; s < 12; s++) nine += std::string(s ? "," : "") + "{\"id\":\"" + std::to_string(s) + "\"}";
    std::string seven = "{\"id\":\"9\",\"tray\":[{\"id\":\"0\"}]}";
    for (int u = 0; u < 7; u++) seven += ",{\"id\":\"" + std::to_string(u) + "\",\"tray\":[" + nine + "],\"tray\":[{\"id\":\"3\"}]}";
    CHECK(parse(amsMsg(seven)) && report.unitCount == BambuReport::MAX_UNITS && report.units[0].id == 9 &&
          report.units[0].slotCount == 1 && slot(0, 0).index == 0 && report.units[5].id == 4 && report.units[5].slotCount == 1 &&
          slot(5, 0).index == 3 && report.unitsDropped == 2,
          "a repeated tray list in a unit past the capacity does not empty the last unit that was kept");
    CHECK(sameInChunks(printMsg("\"ams_mapping\":[0,1],\"ams_mapping\":[2],\"ams_mapping2\":[" + pair(1, 1) + "],\"ams_mapping2\":[]")) &&
          sameInChunks(amsMsg(seven)),
          "the same in any chunking");
}

static void testProjectFields() {
    CHECK(parse(printMsg("\"result\":\"SUCCESS\"")) && report.hasResult && strcmp(report.result, "SUCCESS") == 0, "result");
    CHECK(parse(printMsg("\"result\":\"SUCCESS_BUT_MUCH_LONGER\"")) && report.hasResult && strcmp(report.result, "SUCCESS_BUT_MUC") == 0,
          "a long result is cut, so it no longer reads SUCCESS");
    CHECK(parse(printMsg("\"result\":0")) && !report.hasResult && report.fieldsRejected == 1, "a result that is not a string is rejected");

    const std::string base = "https://example.com/f.3mf?sig=";
    const std::string fits = base + std::string(BambuProject::URL_MAX - 1 - base.size(), 'u');
    CHECK(parse(printMsg("\"url\":\"" + fits + "\"")) && report.project.hasUrl && !report.urlTruncated &&
          report.project.url == fits && report.usable(),
          "a url of 767 bytes fits");
    CHECK(!parse(printMsg("\"url\":\"" + fits + "X\"")) && report.project.hasUrl && report.urlTruncated && report.scanned &&
          !report.usable() && report.project.url == fits,
          "one byte more: the report is flagged and not usable");
    CHECK(!parse(printMsg("\"command\":\"project_file\",\"url\":\"" + std::string(5000, 'u') + "\",\"result\":\"SUCCESS\"")) &&
          report.urlTruncated && report.scanned && strlen(report.project.url) == BambuProject::URL_MAX - 1 &&
          report.command == BambuCommand::ProjectFile && report.hasResult,
          "a very long url: flagged, the rest still read");
    CHECK(parse(printMsg("\"url\":\"\"")) && report.project.hasUrl && report.project.url[0] == '\0' && !report.urlTruncated, "an empty url");
    CHECK(parse(printMsg("\"url\":\"a\\/b\\u0026c\"")) && strcmp(report.project.url, "a/b&c") == 0, "escapes in a url are resolved");
    CHECK(parse(printMsg("\"url\":null")) && !report.project.hasUrl && !report.urlTruncated && report.fieldsRejected == 1,
          "a url that is not a string is rejected");

    const std::string path = "Metadata/" + std::string(BambuProject::PARAM_MAX - 1 - 9, 'p');
    CHECK(parse(printMsg("\"param\":\"" + path + "\"")) && report.project.hasParam && !report.paramTruncated && report.project.param == path,
          "a param of 127 bytes fits");
    CHECK(!parse(printMsg("\"param\":\"" + path + "X\"")) && report.paramTruncated && report.scanned && !report.usable() &&
          report.project.param == path,
          "one byte more: a cut path is no path, the report is not usable");
    CHECK(parse(printMsg("\"param\":7")) && !report.project.hasParam && report.fieldsRejected == 1, "a param that is not a string is rejected");
    CHECK(parse("{\"print\":{\"command\":\"project_file\",\"result\":\"SUCCESS\",\"param\":\"Metadata/\\uD83D\\uDE00.gcode\"}}") &&
          strcmp(report.project.param, "Metadata/\xF0\x9F\x98\x80.gcode") == 0 && !report.paramTruncated && report.usable(),
          "a path with an escaped surrogate pair is the same path as with the character written out");

    CHECK(parse(printMsg("\"md5\":\"0123456789abcdefABCDEF0123456789\"")) && report.project.hasMd5 &&
          strcmp(report.project.md5, "0123456789abcdefABCDEF0123456789") == 0,
          "md5: 32 hex digits in either case");
    for (const char* md5 : {"\"0123456789abcdef0123456789abcde\"", "\"0123456789abcdef0123456789abcdef0\"", "\"0123456789abcdef0123456789abcdeg\"",
                            "\"\"", "\"g123456789abcdef0123456789abcdef\"", "12345678901234567890123456789012", "null"}) {
        CHECK(parse(printMsg(std::string("\"md5\":") + md5)) && !report.project.hasMd5 && report.project.md5[0] == '\0' &&
              report.fieldsRejected == 1 && report.usable(),
              (std::string("an md5 that is not 32 hex digits is rejected: ") + md5).c_str());
    }
    CHECK(parse(printMsg("\"md5\":\"" + std::string(900, 'a') + "\"")) && !report.project.hasMd5, "an md5 longer than the scan buffer is rejected");

    CHECK(parse(printMsg("\"plate_idx\":\"3\"")) && report.project.hasPlateIndex && report.project.plateIndex == 3 &&
          parse(printMsg("\"plate_idx\":4")) && report.project.plateIndex == 4,
          "plate_idx as a string and as a number");
    CHECK(parse(printMsg("\"plate_idx\":\"one\"")) && !report.project.hasPlateIndex && report.fieldsRejected == 1, "a bad plate_idx is rejected");
    CHECK(parse(printMsg("\"use_ams\":true")) && report.project.hasUseAms && report.project.useAms &&
          parse(printMsg("\"use_ams\":false")) && report.project.hasUseAms && !report.project.useAms,
          "use_ams true and false");
    for (const char* v : {"\"true\"", "1", "null"}) {
        CHECK(parse(printMsg(std::string("\"use_ams\":") + v)) && !report.project.hasUseAms && !report.project.useAms &&
              report.fieldsRejected == 1,
              (std::string("a use_ams that is not true or false is rejected: ") + v).c_str());
    }
}

// Past MAX_DEPTH the scanner follows only brackets and strings, so a byte
// there is not checked. A message that went that deep cannot be vouched for.
static void testTooDeepToCheck() {
    const size_t max = BambuJsonScan::MAX_DEPTH;
    const std::string deep = std::string(max, '[') + "[@ , ::]" + std::string(max, ']');
    CHECK(!parse(printMsg("\"zz\":" + deep + ",\"layer_num\":7")) && report.scanned && report.unchecked && !report.usable() &&
          report.hasLayerNum,
          "an unchecked byte deep inside an unrelated field makes the report unusable");
    const std::string wellFormed = std::string(max, '[') + "[1]" + std::string(max, ']');
    CHECK(!parse(printMsg("\"zz\":" + wellFormed + ",\"layer_num\":7")) && report.unchecked && !report.usable(),
          "so does content that is only too deep to check");
    const std::string limit = std::string(max - 3, '[') + "1" + std::string(max - 3, ']');
    CHECK(parse(printMsg("\"zz\":" + limit + ",\"layer_num\":7")) && !report.unchecked && report.usable(),
          "a message that stays within MAX_DEPTH is usable");
    CHECK(parse(printMsg("\"layer_num\":7")) && !report.unchecked, "the flag does not outlive its message");
}

// A value that is rejected leaves no flag of an earlier one behind.
static void testRejectedReplacement() {
    const std::string longUrl = std::string(BambuProject::URL_MAX + 10, 'u');
    CHECK(parse(printMsg("\"url\":\"" + longUrl + "\",\"url\":null,\"layer_num\":3")) && !report.project.hasUrl &&
          !report.urlTruncated && report.project.url[0] == '\0' && report.fieldsRejected == 1 && report.usable() &&
          report.layerNum == 3,
          "an overlong url followed by url:null: the url is rejected, the report stays usable");
    CHECK(!parse(printMsg("\"url\":null,\"url\":\"" + longUrl + "\"")) && report.urlTruncated && !report.usable(),
          "an overlong url that comes last still flags the report");
    const std::string longParam = std::string(BambuProject::PARAM_MAX + 10, 'p');
    CHECK(parse(printMsg("\"param\":\"" + longParam + "\",\"param\":5")) && !report.project.hasParam && !report.paramTruncated &&
          report.usable(),
          "the same for param");
    CHECK(parse(printMsg("\"subtask_name\":\"" + std::string(200, 'n') + "\",\"subtask_name\":false")) && !report.hasSubtaskName &&
          !report.subtaskNameTruncated && report.subtaskName[0] == '\0',
          "and for subtask_name");
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"1\",\"tray_type\":\"" + std::string(40, 't') + "\",\"tray_type\":0}]}")) &&
          report.unitCount == 1 && report.units[0].slotCount == 1 && !report.units[0].slots[0].hasType &&
          !report.units[0].slots[0].typeTruncated && !report.units[0].slots[0].loaded,
          "and for tray_type");
}

// An object or array where a scalar belongs is a malformed value: the field
// is rejected, as it is for null, and an earlier value of it does not stand.
static void testTaskId() {
    CHECK(parse(printMsg("\"task_id\":\"1578617667\"")) && report.hasTaskId && strcmp(report.taskId, "1578617667") == 0,
          "task_id as a string, as a P3C sends it");
    CHECK(parse(printMsg("\"task_id\":1578617667")) && report.hasTaskId && strcmp(report.taskId, "1578617667") == 0,
          "task_id as a number");
    CHECK(parse(printMsg("\"task_id\":\"123456789012345678901234567890\"")) && !report.hasTaskId &&
              report.taskId[0] == '\0' && report.fieldsRejected == 1,
          "a task_id too long to keep whole is left out");
    CHECK(parse(printMsg("\"task_id\":true")) && !report.hasTaskId && report.fieldsRejected == 1, "true is no task_id");
    CHECK(parse(printMsg("\"task_id\":100.0")) && !report.hasTaskId && report.taskId[0] == '\0' && report.fieldsRejected == 1,
          "a number that is not whole digits is no task_id");
    CHECK(parse(printMsg("\"task_id\":\"unknown\"")) && !report.hasTaskId && report.fieldsRejected == 1 &&
              parse(printMsg("\"task_id\":-5")) && !report.hasTaskId && parse(printMsg("\"task_id\":\" 100\"")) &&
              !report.hasTaskId,
          "nor is a word, a negative number or digits with a space");
    CHECK(parse(printMsg("\"task_id\":\"\"")) && report.hasTaskId && report.taskId[0] == '\0' &&
              report.fieldsRejected == 0,
          "an empty string is read and names no task, as before");
    CHECK(parse(printMsg("\"gcode_state\":\"RUNNING\"")) && !report.hasTaskId, "a report without it has none");
}

static void testContainerAtScalarField() {
    static const char* const FIELDS[][2] = {
        {"command", "\"push_status\""}, {"gcode_state", "\"RUNNING\""}, {"layer_num", "1"}, {"total_layer_num", "1"},
        {"mc_percent", "1"}, {"subtask_name", "\"n\""}, {"result", "\"SUCCESS\""}, {"url", "\"u\""}, {"param", "\"p\""},
        {"md5", "\"0123456789abcdef0123456789abcdef\""}, {"plate_idx", "1"}, {"use_ams", "true"},
    };
    for (const auto& field : FIELDS) {
        for (const char* box : {"{}", "[]", "{\"a\":[1]}"}) {
            const std::string f = std::string("\"") + field[0] + "\":";
            const bool ok = parse(printMsg(f + field[1] + "," + f + box)) && report.fieldsRejected == 1 && report.usable() &&
                            !report.hasCommand && !report.hasGcodeState && !report.hasLayerNum && !report.hasTotalLayers &&
                            !report.hasPercent && !report.hasSubtaskName && !report.hasResult && !report.project.hasUrl &&
                            !report.project.hasParam && !report.project.hasMd5 && !report.project.hasPlateIndex &&
                            !report.project.hasUseAms;
            CHECK(ok, (std::string("a container at ") + field[0] + " is rejected: " + box).c_str());
        }
    }
    CHECK(parse(printMsg("\"command\":\"project_file\",\"result\":\"SUCCESS\",\"result\":{}")) && report.hasCommand &&
          !report.hasResult && report.fieldsRejected == 1,
          "result SUCCESS followed by result {} leaves no result");
    CHECK(parse(printMsg("\"ams\":{\"tray_exist_bits\":\"3\",\"tray_exist_bits\":[]}")) && !report.hasTrayExistBits &&
          report.trayExistBits == 0 && report.fieldsRejected == 1,
          "tray_exist_bits");
    CHECK(parse(amsMsg("{\"id\":{},\"tray\":[{\"id\":\"0\",\"tray_type\":\"PLA\"}]}")) && report.unitCount == 0 &&
          report.unitsDropped == 1 && report.fieldsRejected == 1,
          "a unit id");
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"1\",\"tray_type\":\"PLA\",\"tray_type\":{},\"tray_color\":\"112233FF\","
                       "\"tray_color\":[],\"tray_info_idx\":\"GFA00\",\"tray_info_idx\":{},\"state\":3,\"state\":[0],\"remain\":5,"
                       "\"remain\":{\"a\":1}}]}")) &&
          report.unitCount == 1 && report.units[0].slotCount == 1 && !report.units[0].slots[0].bare() &&
          !report.units[0].slots[0].hasState && !report.units[0].slots[0].loaded && report.fieldsRejected == 5,
          "the fields of a slot; the slot is malformed, not bare");
    CHECK(parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":{},\"tray_type\":\"PLA\"}]}")) && report.units[0].slotCount == 0 &&
          report.slotsDropped == 1 && report.fieldsRejected == 1,
          "a slot id");
    CHECK(parse(deviceMsg("\"extruder\":{\"info\":[{\"snow\":2,\"snow\":{}}]}")) && !report.hasSourceId && report.fieldsRejected == 1,
          "snow");
    CHECK(parse(printMsg("\"ams_mapping\":[1,[4],{},4]")) && report.project.filamentCount == 4 &&
          feeds(report.project.filamentSlots[0], 0, 1) && !report.project.filamentSlots[1].valid &&
          !report.project.filamentSlots[2].valid && feeds(report.project.filamentSlots[3], 1, 0) && report.fieldsRejected == 2,
          "an entry of ams_mapping");
    CHECK(parse(printMsg("\"ams_mapping2\":[{\"ams_id\":{},\"slot_id\":1},{\"ams_id\":0,\"slot_id\":[]},{\"ams_id\":0,\"slot_id\":2}]")) &&
          report.project.filamentCount == 3 && !report.project.filamentSlots[0].valid && !report.project.filamentSlots[1].valid &&
          feeds(report.project.filamentSlots[2], 0, 2) && report.fieldsRejected == 2,
          "ams_id and slot_id of ams_mapping2");
    CHECK(parse(printMsg("\"ams_mapping\":[1],\"ams_mapping2\":[{\"ams_id\":0,\"slot_id\":3}],\"ams\":{\"ams\":[{\"id\":\"0\","
                         "\"tray\":[{\"id\":\"1\",\"tray_type\":\"PLA\"}]}]},\"device\":{\"extruder\":{\"info\":[{\"snow\":2}]}}")) &&
          report.fieldsRejected == 0 && report.project.filamentCount == 1 && feeds(report.project.filamentSlots[0], 0, 3) &&
          report.unitCount == 1 && report.units[0].slots[0].loaded && report.hasSourceId,
          "the lists and the objects that hold fields are not rejected");
}

// The report sits between guard bytes: a write outside it shows up there.
struct GuardedReport {
    unsigned char before[1024];
    BambuReport report;
    unsigned char after[64];
};

static bool guardsIntact(const GuardedReport& g) {
    for (unsigned char b : g.before) if (b != 0xA5) return false;
    for (unsigned char b : g.after) if (b != 0xA5) return false;
    return true;
}

static void testTrayListWithoutUnit() {
    static GuardedReport g;
    memset(&g, 0xA5, sizeof(g));
    BambuReportParser parser;
    const std::string replaced = printMsg("\"ams\":{\"ams\":[{\"id\":\"0\",\"tray\":[{\"id\":\"1\"}]}],\"ams\":[],"
                                          "\"ams\":{\"x\":{\"tray\":[{\"id\":\"2\"}]}}}");
    parser.begin(&g.report);
    parser.feed(replaced.data(), replaced.size());
    CHECK(parser.finish() && g.report.unitCount == 0 && guardsIntact(g),
          "a tray list under an object-shaped unit level, after the unit list was replaced, writes nowhere");

    const std::string unit = amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"1\"}]}");
    const std::string objectShaped = printMsg("\"ams\":{\"ams\":{\"x\":{\"tray\":[{\"id\":\"2\"}]}}}");
    parser.begin(&g.report);
    parser.feed(unit.data(), unit.size());
    parser.finish();
    parser.begin(&g.report);
    parser.feed(objectShaped.data(), objectShaped.size());
    CHECK(parser.finish() && g.report.unitCount == 0 && guardsIntact(g),
          "nor in the message after one that had a unit");

    parser.begin(&g.report);
    const std::string twice = amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"1\"}],\"tray\":[{\"id\":\"3\"}]}");
    parser.feed(twice.data(), twice.size());
    CHECK(parser.finish() && g.report.unitCount == 1 && g.report.units[0].slotCount == 1 && g.report.units[0].slots[0].index == 3 &&
          guardsIntact(g),
          "a second tray list under a live unit still replaces the first");
}

// The objects the fields sit in follow the last-key rule like the lists do.
static void testRepeatedParents() {
    CHECK(parse("{\"print\":{\"gcode_state\":\"FINISH\"},\"print\":{}}") && !report.hasGcodeState,
          "a second print object replaces the first: no gcode_state is left");

    static BambuReport alone;
    const std::string first =
        "\"command\":\"project_file\",\"result\":\"SUCCESS\",\"url\":\"ftp://a\",\"param\":\"p\",\"md5\":\"00112233445566778899aabbccddeeff\","
        "\"plate_idx\":1,\"use_ams\":true,\"subtask_name\":\"Old\",\"gcode_state\":\"RUNNING\",\"layer_num\":7,\"total_layer_num\":9,"
        "\"mc_percent\":5,\"ams_mapping\":[0,1],\"ams_mapping2\":[" + pair(0, 0) + "],"
        "\"device\":{\"extruder\":{\"info\":[{\"snow\":2}]}},"
        "\"ams\":{\"ams\":[{\"id\":\"0\",\"tray\":[{\"id\":\"1\",\"tray_type\":\"PLA\"}]}],\"tray_exist_bits\":\"2\"}";
    const std::string second = "\"layer_num\":3";
    parseInto(&alone, printMsg(second));
    CHECK(parse("{\"print\":{" + first + "},\"print\":{" + second + "}}") && memcmp(&alone, &report, sizeof(report)) == 0,
          "nothing of the first print object is left, lists and units included");
    CHECK(parse("{\"print\":{" + first + "},\"print\":{" + first + "},\"print\":{" + second + "}}") &&
          memcmp(&alone, &report, sizeof(report)) == 0,
          "also after several");
    CHECK(parse("{\"print\":{\"layer_num\":3},\"print\":[1]}") && !report.hasLayerNum && report.fieldsRejected == 1 &&
          parse("{\"print\":{\"layer_num\":3},\"print\":\"x\"}") && !report.hasLayerNum && report.fieldsRejected == 1 &&
          parse("{\"print\":{\"layer_num\":3},\"print\":null,\"print\":{\"mc_percent\":4}}") && !report.hasLayerNum &&
          report.hasPercent && report.fieldsRejected == 1,
          "a print that is no object clears the one before as well and is rejected");

    CHECK(parse(printMsg("\"ams\":{\"ams\":[{\"id\":\"0\",\"tray\":[{\"id\":\"1\"}]}],\"tray_exist_bits\":\"2\"},\"ams\":{}")) &&
          report.unitCount == 0 && !report.hasTrayExistBits && report.trayExistBits == 0,
          "a second ams object replaces the first: no unit and no bits are left");
    CHECK(parse(printMsg("\"ams\":{\"tray_exist_bits\":\"2\"},\"ams\":{\"ams\":[{\"id\":\"1\"}]}")) && !report.hasTrayExistBits &&
          report.unitCount == 1 && report.units[0].id == 1 && report.unitsDropped == 0,
          "only what the last ams object says is kept");
    CHECK(parse(printMsg("\"ams\":{\"ams\":[{\"tray\":[{\"id\":\"0\"}]}]},\"ams\":{}")) && report.unitCount == 0 &&
          report.unitsDropped == 1,
          "a unit without id in the first ams object is still counted as dropped");
    CHECK(parse(printMsg("\"ams\":{\"ams\":[{\"id\":\"0\"}],\"tray_exist_bits\":\"2\"},\"ams\":[]")) && !report.hasTrayExistBits &&
          report.unitCount == 0 && report.fieldsRejected == 1 &&
          parse(printMsg("\"ams\":{\"tray_exist_bits\":\"2\"},\"ams\":7")) && !report.hasTrayExistBits && report.fieldsRejected == 1,
          "an ams that is no object clears the one before as well and is rejected");
    CHECK(parse(printMsg("\"ams\":{\"ams\":[{\"id\":\"0\"}],\"ams\":{}}")) && report.unitCount == 0 && report.fieldsRejected == 1 &&
          parse(amsMsg("{\"id\":\"0\",\"tray\":[{\"id\":\"1\"}],\"tray\":\"x\"}")) && report.unitCount == 1 &&
          report.units[0].slotCount == 0 && report.fieldsRejected == 1,
          "so does a unit list or a tray list that is no array");

    CHECK(parse(printMsg("\"device\":{\"extruder\":{\"info\":[{\"snow\":2}]}},\"device\":{}")) && !report.hasSourceId &&
          parse(printMsg("\"device\":{\"extruder\":{\"info\":[{\"snow\":2}]},\"extruder\":{}}")) && !report.hasSourceId &&
          parse(printMsg("\"device\":{\"extruder\":{\"info\":[{\"snow\":2}],\"info\":[]}}")) && !report.hasSourceId,
          "a second device, extruder or info list takes the source with it");
    CHECK(parse(printMsg("\"device\":{\"extruder\":{\"info\":[{\"snow\":2}]}},\"device\":{\"extruder\":{\"info\":[{\"snow\":3}]}}")) &&
          report.hasSourceId && report.sourceId == 3 &&
          parse(printMsg("\"device\":{\"extruder\":{\"info\":[{\"snow\":2}],\"info\":{}}}")) && !report.hasSourceId &&
          report.fieldsRejected == 1 &&
          parse(printMsg("\"device\":{\"extruder\":{\"info\":[{\"snow\":2}]},\"extruder\":[]}")) && !report.hasSourceId &&
          report.fieldsRejected == 1 &&
          parse(printMsg("\"device\":{\"extruder\":{\"info\":[{\"snow\":2}]}},\"device\":5")) && !report.hasSourceId &&
          report.fieldsRejected == 1,
          "the last one gives the source; a device, extruder or info of the wrong kind clears it and is rejected");
    CHECK(parse(printMsg("\"device\":{\"extruder\":{\"info\":[{\"snow\":2}]},\"zz\":{}},\"zz\":{\"device\":{}}")) && report.sourceId == 2 &&
          parse("{\"print\":{\"device\":{\"extruder\":{\"info\":[{\"snow\":2}]}}},\"system\":{\"device\":{},\"print\":{}}}") &&
          report.sourceId == 2,
          "objects of the same name somewhere else replace nothing");

    CHECK(sameInChunks("{\"print\":{" + first + "},\"print\":{" + second + "}}") &&
          sameInChunks(printMsg("\"ams\":{\"ams\":[{\"tray\":[{\"id\":\"0\"}]}]},\"ams\":{\"ams\":[{\"id\":\"1\"}]}")),
          "the same in any chunking");
}

static void testReuse() {
    static BambuReport fresh;
    static BambuReport reused;
    const std::string project = readFixture("project_file.json");
    const std::string status = readFixture("status_running_white_layer14.json");
    const std::string small = printMsg("\"layer_num\":3");
    for (const std::string* second : {&status, &project, &small}) {
        memset(&fresh, 0x5A, sizeof(fresh));
        parseInto(&fresh, *second);
        for (const std::string* first : {&project, &status}) {
            parseInto(&reused, *first);
            parseInto(&reused, *second);
            CHECK(memcmp(&fresh, &reused, sizeof(fresh)) == 0, "a report holds nothing of the message parsed before it");
        }
    }
    parseInto(&reused, status.substr(0, 9000));
    parseInto(&reused, small);
    memset(&fresh, 0, sizeof(fresh));
    parseInto(&fresh, small);
    CHECK(memcmp(&fresh, &reused, sizeof(fresh)) == 0, "nor of a message that was cut off in the middle");

    parseInto(&reused, status);
    {
        static BambuReportParser parser;
        parser.begin(&reused);
        parser.feed(status.data(), 9000);
        parser.begin(&reused);
        parser.feed(status.data(), status.size());
        parser.finish();
        parseInto(&fresh, status);
        CHECK(memcmp(&fresh, &reused, sizeof(fresh)) == 0, "a message given up without finish() leaves nothing behind either");
    }

    BambuReportParser idle;
    idle.feed("{\"print\":{\"layer_num\":2}}", 25);
    CHECK(!idle.finish(), "feed and finish before begin do nothing");
    BambuReport local;
    idle.begin(&local);
    idle.feed("{\"print\":{\"layer_num\":2}}", 25);
    CHECK(idle.finish() && local.layerNum == 2, "a parser fills whichever report begin() names");
    memset(&local, 0x77, sizeof(local));
    idle.feed("{\"print\":{\"layer_num\":9}}", 25);
    const bool finishedAgain = idle.finish();
    bool untouched = true;
    for (size_t i = 0; i < sizeof(local); i++) untouched = untouched && reinterpret_cast<const unsigned char*>(&local)[i] == 0x77;
    CHECK(!finishedAgain && untouched, "after finish() the report is let go: not a byte of it is written");
}

int main() {
    printf("=== Bambu report parser tests ===\n");
    for (const StatusExpectation& e : STATUS) testStatusFixture(e);
    for (const SpoolExpectation& e : SPOOL) testSpoolFixture(e);
    testTrayExistBits();
    testProjectFile();
    testFilamentSetting();
    testTruncatedAndCorrupted();
    testTopLevel();
    testStatusFields();
    testIntegers();
    testSource();
    testUnitsAndSlots();
    testSlotFlags();
    testRepeatedLists();
    testDroppedUnitsAndSlots();
    testFilamentMap();
    testProjectFields();
    testReuse();
    testTooDeepToCheck();
    testRejectedReplacement();
    testContainerAtScalarField();
    testTaskId();
    testTrayListWithoutUnit();
    testRepeatedParents();
    printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
