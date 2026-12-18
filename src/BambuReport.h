#ifndef BAMBU_REPORT_H
#define BAMBU_REPORT_H

#include "BambuJsonScan.h"
#include "BambuTray.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

// BambuReport — the few fields the scanner needs out of one message a Bambu
// printer publishes on its report topic (issue #387).
//
// Everything of interest sits under the top-level "print" object:
//   command, gcode_state, layer_num, total_layer_num, mc_percent, subtask_name,
//   task_id                            the cloud task a status or a print start is about
//   device.extruder.info[0].snow       what feeds the extruder now
//   ams.ams[].id and .tray[]           the AMS units and their slots
//   ams.tray_exist_bits                which slots have a spool in them
//   result, url, param, md5, plate_idx, use_ams, ams_mapping, ams_mapping2
//                                      the project_file message that starts a print
//
// A P3C sends its whole status every second; a P1 or an A1 sends only what
// changed. So every field has a flag saying whether this message carried it,
// and only the units and slots that appeared are listed.
//
// A slot has two states that do not move together. tray_exist_bits says a
// spool is in the slot: a hex string with one bit per slot, numbered like the
// flat indexes BambuTray::fromFlatIndex() decodes. tray_type says the slot is
// described. Seen on a P3C: the bit rises the moment a spool goes in, and the
// type follows about 25 seconds later, once the AMS has read the spool; a
// slot can also keep its bit with an empty type for good.
//
// A slot object lists what the message said about the slot and no more: an
// older printer may send a slot with only the field that changed. So each
// slot field has its flag too, and a slot without a tray_type is merely not
// described by this message. Whether it is empty is for the reader to decide,
// from the bit or from the slot being bare(). A slot with a field that was
// rejected is not bare: it said something, only not in a form this parser reads.
//
// A key that comes twice in one object is read like any JSON reader would:
// the last one counts. That holds for the lists and for the objects the fields
// sit in as well: a second print, ams, device or extruder object, info list,
// ams_mapping, ams_mapping2, unit list or tray list replaces the first one
// whole. One of the wrong kind, such as an array or a plain value where an
// object belongs, clears the first one as well and is counted in
// fieldsRejected.
//
// The printer is not consistent about types: plate_idx is "1" in one message
// and 1 in another, unit and slot ids are strings of digits. Whole numbers are
// therefore read from either form. A field whose value is not what it should
// be is left out and counted in fieldsRejected; so is an object or an array
// where a single value belongs.
//
// ams_mapping2 gives the tray of each gcode filament and is preferred;
// ams_mapping is used when a message has no ams_mapping2.
//
// Fixed capacity: units, slots and filaments past it are counted and dropped.
// A message that did not scan as JSON, went deeper than the scanner checks, or
// whose url or param did not fit, is not usable(): the rest of its fields may
// be half filled or come from bytes that were never checked.
//
// Pure logic: no heap, no Arduino. All-zero is the empty state of every struct
// here, so a report is cleared with memset.

enum class BambuCommand : uint8_t { None, PushStatus, ProjectFile, AmsFilamentSetting, Other };

// Unknown is a state this firmware has no name for; it is not an error.
enum class BambuGcodeState : uint8_t { Unknown, Idle, Prepare, Running, Pause, Finish, Failed };

struct BambuReportSlot {
    static constexpr size_t TYPE_MAX = 16;
    static constexpr size_t INFO_IDX_MAX = 12;

    uint8_t index;  // 0-based within the unit
    bool hasType;   // tray_type was there, empty or not
    bool loaded;    // described: tray_type is there and not empty
    bool typeTruncated;
    bool hasColor;
    bool hasInfoIdx;
    bool hasState;
    bool hasRemain;
    uint8_t rejected;  // one bit per field whose last value was rejected; the id has none
    uint32_t color;  // 0xRRGGBBAA
    int32_t state;
    int32_t remain;  // percent left; the printer sends -1 when it cannot tell
    char type[TYPE_MAX];
    char infoIdx[INFO_IDX_MAX];

    // Nothing but an id and perhaps a state: how a P3C shows a slot it has
    // nothing to say about, an empty one above all. A field that was there
    // but rejected makes the slot malformed, not bare.
    bool bare() const { return !hasType && !hasColor && !hasInfoIdx && !hasRemain && rejected == 0; }
};

struct BambuReportUnit {
    static constexpr size_t MAX_SLOTS = 9;

    uint8_t id;  // the printer's unit id, as in BambuSlot::ams
    uint8_t slotCount;
    BambuReportSlot slots[MAX_SLOTS];
};

// What a project_file message says about the print it starts.
struct BambuProject {
    static constexpr size_t URL_MAX = 768;
    static constexpr size_t PARAM_MAX = 128;
    static constexpr size_t MD5_LEN = 32;
    static constexpr size_t MAX_FILAMENTS = 32;

    bool hasUrl;
    bool hasParam;
    bool hasMd5;
    bool hasPlateIndex;
    bool hasUseAms;
    bool useAms;
    uint8_t filamentCount;
    int32_t plateIndex;
    // filamentSlots[i] feeds gcode filament i; an unused filament is not valid.
    BambuSlot filamentSlots[MAX_FILAMENTS];
    char md5[MD5_LEN + 1];
    char param[PARAM_MAX];  // the gcode's path inside the .3mf
    char url[URL_MAX];
};

struct BambuReport {
    static constexpr size_t MAX_UNITS = 6;
    static constexpr size_t SUBTASK_NAME_MAX = 96;
    static constexpr size_t RESULT_MAX = 16;
    static constexpr size_t TASK_ID_MAX = 24;
    static constexpr int TRAY_BITS = 64;

    bool scanned;  // the message was one whole JSON document
    bool unchecked;  // part of it was nested too deep for the scanner to check
    BambuJsonError scanError;
    bool urlTruncated;
    bool paramTruncated;

    bool hasCommand;
    bool hasGcodeState;
    bool hasLayerNum;
    bool hasTotalLayers;
    bool hasPercent;
    bool hasSourceId;
    bool hasSubtaskName;
    bool subtaskNameTruncated;
    bool hasResult;
    bool hasTrayExistBits;
    bool hasTaskId;

    BambuCommand command;
    BambuGcodeState gcodeState;
    int32_t layerNum;  // 1-based: the layer being printed now
    int32_t totalLayers;
    int32_t percent;
    uint32_t sourceId;  // decode with BambuTray::fromSourceId()
    uint64_t trayExistBits;  // bit n: a spool is in the slot with flat index n
    char subtaskName[SUBTASK_NAME_MAX];
    char result[RESULT_MAX];
    char taskId[TASK_ID_MAX];  // digits, as a string or a number in the message

    uint8_t unitCount;
    BambuReportUnit units[MAX_UNITS];
    BambuProject project;

    uint32_t unitsDropped;
    uint32_t slotsDropped;
    uint32_t filamentsDropped;
    uint32_t fieldsRejected;

    bool usable() const { return scanned && !unchecked && !urlTruncated && !paramTruncated; }

    // False as well when this message did not carry tray_exist_bits: the
    // bits are all zero then.
    bool spoolPresent(int flatIndex) const {
        if (flatIndex < 0 || flatIndex >= TRAY_BITS) return false;
        return ((trayExistBits >> flatIndex) & 1u) != 0;
    }
};

static_assert(std::is_trivial<BambuReport>::value, "BambuReport is cleared with memset");

class BambuReportParser {
public:
    BambuReportParser() : scan_(KEYS, KEY_COUNT, value_, sizeof(value_), &BambuReportParser::onValue, this) {
        scan_.setOpenFn(&BambuReportParser::onOpen);
    }

    // The scanner keeps a pointer to this object.
    BambuReportParser(const BambuReportParser&) = delete;
    BambuReportParser& operator=(const BambuReportParser&) = delete;

    // Starts a message. The report is cleared and filled while the bytes are
    // fed; it must stay alive until finish().
    void begin(BambuReport* report) {
        report_ = report;
        memset(static_cast<void*>(report_), 0, sizeof(*report_));
        scan_.reset();
        forgetUnit();
        flatSeen_ = pairSeen_ = 0;
    }

    void feed(const char* data, size_t len) {
        if (report_) scan_.feed(data, len);
    }

    // Call when the message has ended. True when the report is usable().
    bool finish() {
        if (!report_) return false;
        BambuReport& r = *report_;
        r.scanned = scan_.finish();
        r.scanError = scan_.error();
        r.unchecked = scan_.skipped();
        closeUnit();
        const bool pairs = pairSeen_ > 0;
        const size_t seen = pairs ? pairSeen_ : flatSeen_;
        const size_t kept = seen < BambuProject::MAX_FILAMENTS ? seen : BambuProject::MAX_FILAMENTS;
        for (size_t i = 0; i < kept; i++) {
            r.project.filamentSlots[i] =
                pairs ? BambuTray::fromMapping2(pairAms_[i], pairSlot_[i]) : flatSlots_[i];
        }
        r.project.filamentCount = static_cast<uint8_t>(kept);
        r.filamentsDropped = static_cast<uint32_t>(seen - kept);
        report_ = nullptr;
        return r.usable();
    }

private:
    enum Key : uint16_t {
        K_PRINT, K_COMMAND, K_GCODE_STATE, K_LAYER_NUM, K_TOTAL_LAYER_NUM, K_MC_PERCENT,
        K_SUBTASK_NAME, K_DEVICE, K_EXTRUDER, K_INFO, K_SNOW, K_AMS, K_TRAY, K_ID,
        K_TRAY_TYPE, K_TRAY_COLOR, K_TRAY_INFO_IDX, K_STATE, K_REMAIN, K_RESULT, K_URL,
        K_PARAM, K_MD5, K_PLATE_IDX, K_USE_AMS, K_AMS_MAPPING, K_AMS_MAPPING2, K_AMS_ID,
        K_SLOT_ID, K_TRAY_EXIST_BITS, K_TASK_ID, KEY_COUNT
    };

    // Same order as Key.
    static constexpr const char* KEYS[] = {
        "print", "command", "gcode_state", "layer_num", "total_layer_num", "mc_percent",
        "subtask_name", "device", "extruder", "info", "snow", "ams", "tray", "id",
        "tray_type", "tray_color", "tray_info_idx", "state", "remain", "result", "url",
        "param", "md5", "plate_idx", "use_ams", "ams_mapping", "ams_mapping2", "ams_id",
        "slot_id", "tray_exist_bits", "task_id",
    };
    static_assert(sizeof(KEYS) / sizeof(KEYS[0]) == KEY_COUNT, "KEYS and Key must match");
    static_assert(K_REMAIN - K_TRAY_TYPE < 8, "the slot fields after the id fit BambuReportSlot::rejected");

    BambuJsonScan scan_;
    BambuReport* report_ = nullptr;
    char value_[BambuProject::URL_MAX];

    // The unit and the slot being filled, by their place in the arrays; any
    // value in a slot object opens the slot. A unit or slot is given up when
    // its last field has gone by without a usable id.
    uint16_t unitIndex_ = BambuJsonScan::NO_INDEX;
    uint16_t slotIndex_ = BambuJsonScan::NO_INDEX;
    bool unitKept_ = false;
    bool unitIdSeen_ = false;
    bool slotKept_ = false;
    bool slotIdSeen_ = false;

    size_t flatSeen_ = 0;
    size_t pairSeen_ = 0;
    BambuSlot flatSlots_[BambuProject::MAX_FILAMENTS] = {};
    int16_t pairAms_[BambuProject::MAX_FILAMENTS] = {};
    int16_t pairSlot_[BambuProject::MAX_FILAMENTS] = {};

    // Fits no field: what a container at a single-value field is read as.
    static constexpr BambuJsonValue CONTAINER{BambuJsonType::Null, "", 0, false};

    static void onOpen(void* context, const BambuJsonScan& scan) {
        static_cast<BambuReportParser*>(context)->opened(scan);
    }

    enum class Kind : uint8_t { Value, Object, Array };

    // A container sits at depth - 1 levels, like a value, and is rejected
    // where a single value belongs. Each object or list the parser reads
    // fields from starts afresh where it opens, so a key that comes twice
    // leaves the last one and nothing of the one before.
    void opened(const BambuJsonScan& scan) {
        const size_t depth = scan.depth();
        replaced(scan, depth - 1, scan.isArray(depth - 1) ? Kind::Array : Kind::Object);
        handle(scan, depth - 1, CONTAINER);
    }

    // A value of any kind at `depth` levels. Where fields are read from what
    // sits there, whatever an earlier one of the same key gave is cleared;
    // a value that is not the object or list wanted there is also rejected.
    void replaced(const BambuJsonScan& scan, size_t depth, Kind kind) {
        if (depth == 0 || scan.key(0) != K_PRINT) return;
        const uint16_t field = scan.key(1);
        Kind wanted = Kind::Object;
        if (depth == 1) {
            clearPrint();
        } else if (depth == 2 && field == K_AMS) {
            clearAms();
        } else if (field == K_DEVICE && sourcePath(scan, depth)) {
            clearSource();
            if (depth == 4) wanted = Kind::Array;
        } else {
            wanted = Kind::Array;
            if (depth == 2 && field == K_AMS_MAPPING) {
                clearFlat();
            } else if (depth == 2 && field == K_AMS_MAPPING2) {
                clearPairs();
            } else if (depth == 3 && field == K_AMS && scan.key(2) == K_AMS) {
                clearUnits();
            } else if (depth == 5 && field == K_AMS && scan.key(2) == K_AMS &&
                       scan.index(3) != BambuJsonScan::NO_INDEX && scan.key(4) == K_TRAY) {
                trayListOpened(scan.index(3));
            } else {
                return;
            }
        }
        if (kind != wanted) reject();
    }

    // print.device, print.device.extruder or print.device.extruder.info
    static bool sourcePath(const BambuJsonScan& scan, size_t depth) {
        if (depth == 2) return true;
        if (depth < 2 || depth > 4 || scan.key(2) != K_EXTRUDER) return false;
        return depth == 3 || scan.key(3) == K_INFO;
    }

    // Everything read under print. The counts of what was dropped or rejected
    // cover the whole message and stay.
    void clearPrint() {
        closeUnit();
        forgetUnit();
        BambuReport& r = *report_;
        const uint32_t unitsDropped = r.unitsDropped;
        const uint32_t slotsDropped = r.slotsDropped;
        const uint32_t fieldsRejected = r.fieldsRejected;
        memset(static_cast<void*>(&r), 0, sizeof(r));
        r.unitsDropped = unitsDropped;
        r.slotsDropped = slotsDropped;
        r.fieldsRejected = fieldsRejected;
        clearFlat();
        clearPairs();
    }

    void clearAms() {
        clearUnits();
        report_->hasTrayExistBits = false;
        report_->trayExistBits = 0;
    }

    void clearUnits() {
        closeUnit();
        forgetUnit();
        report_->unitCount = 0;
    }

    void clearSource() {
        report_->hasSourceId = false;
        report_->sourceId = 0;
    }

    void clearFlat() {
        flatSeen_ = 0;
        memset(flatSlots_, 0, sizeof(flatSlots_));
    }

    void clearPairs() {
        pairSeen_ = 0;
        memset(pairAms_, -1, sizeof(pairAms_));
        memset(pairSlot_, -1, sizeof(pairSlot_));
    }

    // Only the unit being filled can have had a tray list before this one.
    void trayListOpened(uint16_t unitIndex) {
        if (unitIndex == BambuJsonScan::NO_INDEX || unitIndex != unitIndex_ || !unitKept_) return;
        closeSlot();
        report_->units[report_->unitCount - 1].slotCount = 0;
    }

    static void onValue(void* context, const BambuJsonScan& scan, const BambuJsonValue& value) {
        BambuReportParser* self = static_cast<BambuReportParser*>(context);
        self->replaced(scan, scan.depth(), Kind::Value);
        self->handle(scan, scan.depth(), value);
    }

    static bool isString(const BambuJsonValue& v) { return v.type == BambuJsonType::String; }

    // A whole number, written as a number or as a string of digits. Anything
    // else, true and null included, has a character that is not a digit.
    static bool parseInt(const BambuJsonValue& v, int32_t* out) {
        if (v.truncated) return false;
        const char* p = v.text;
        const bool negative = *p == '-';
        if (negative) p++;
        if (*p == '\0') return false;
        int64_t n = 0;
        for (; *p != '\0'; p++) {
            if (*p < '0' || *p > '9') return false;
            n = n * 10 + (*p - '0');
            if (n > int64_t{INT32_MAX} + 1) return false;
        }
        if (negative) n = -n;
        if (n > INT32_MAX) return false;
        *out = static_cast<int32_t>(n);
        return true;
    }

    // Copies what fits, cut at a whole character. False when anything was lost.
    static bool copyText(const BambuJsonValue& v, char* out, size_t capacity) {
        size_t n = v.length;
        if (n >= capacity) n = BambuJsonScan::utf8Whole(v.text, capacity - 1);
        memcpy(out, v.text, n);
        out[n] = '\0';
        return n == v.length && !v.truncated;
    }

    // A string of exactly `digits` hex characters. A value the scanner had to
    // cut is far longer than any length asked for here.
    static bool parseHex(const BambuJsonValue& v, size_t digits) {
        if (!isString(v) || v.length != digits) return false;
        for (size_t i = 0; i < digits; i++) {
            if (BambuJsonScan::hexValue(v.text[i]) < 0) return false;
        }
        return true;
    }

    static BambuCommand commandFrom(const char* text) {
        if (strcmp(text, "push_status") == 0) return BambuCommand::PushStatus;
        if (strcmp(text, "project_file") == 0) return BambuCommand::ProjectFile;
        if (strcmp(text, "ams_filament_setting") == 0) return BambuCommand::AmsFilamentSetting;
        return BambuCommand::Other;
    }

    static BambuGcodeState stateFrom(const char* text) {
        if (strcmp(text, "IDLE") == 0) return BambuGcodeState::Idle;
        if (strcmp(text, "PREPARE") == 0) return BambuGcodeState::Prepare;
        if (strcmp(text, "RUNNING") == 0) return BambuGcodeState::Running;
        if (strcmp(text, "PAUSE") == 0) return BambuGcodeState::Pause;
        if (strcmp(text, "FINISH") == 0) return BambuGcodeState::Finish;
        if (strcmp(text, "FAILED") == 0) return BambuGcodeState::Failed;
        return BambuGcodeState::Unknown;
    }

    bool reject() {
        report_->fieldsRejected++;
        return false;
    }

    bool takeInt(const BambuJsonValue& v, int32_t* out) { return parseInt(v, out) || reject(); }

    static bool digitsOnly(const char* text) {
        for (const char* c = text; *c; c++) {
            if (*c < '0' || *c > '9') return false;
        }
        return true;
    }

    // False for anything but a string, which leaves `out` empty. `cut` learns
    // whether the text was shortened.
    bool takeText(const BambuJsonValue& v, char* out, size_t capacity, bool* cut = nullptr) {
        if (!isString(v)) {
            out[0] = '\0';
            if (cut) *cut = false;
            return reject();
        }
        const bool whole = copyText(v, out, capacity);
        if (cut) *cut = !whole;
        return true;
    }

    // `depth` levels are around the value; the scanner may have one more open.
    void handle(const BambuJsonScan& scan, size_t depth, const BambuJsonValue& v) {
        if (depth < 2 || scan.key(0) != K_PRINT) return;
        const uint16_t field = scan.key(1);
        if (depth == 2) {
            if (!statusField(field, v)) projectField(field, v);
        } else if (field == K_AMS) {
            amsValue(scan, depth, v);
        } else if (field == K_DEVICE) {
            deviceValue(scan, depth, v);
        } else if (field == K_AMS_MAPPING && depth == 3) {
            flatValue(scan.index(2), v);
        } else if (field == K_AMS_MAPPING2 && depth == 4) {
            pairValue(scan.index(2), scan.key(3), v);
        }
    }

    // False when the field is not one of these.
    bool statusField(uint16_t field, const BambuJsonValue& v) {
        BambuReport& r = *report_;
        switch (field) {
            case K_COMMAND:
                r.hasCommand = isString(v) || reject();
                if (r.hasCommand) r.command = commandFrom(v.text);
                return true;
            case K_GCODE_STATE:
                r.hasGcodeState = isString(v) || reject();
                if (r.hasGcodeState) r.gcodeState = stateFrom(v.text);
                return true;
            case K_LAYER_NUM:       r.hasLayerNum = takeInt(v, &r.layerNum); return true;
            case K_TOTAL_LAYER_NUM: r.hasTotalLayers = takeInt(v, &r.totalLayers); return true;
            case K_MC_PERCENT:      r.hasPercent = takeInt(v, &r.percent); return true;
            case K_SUBTASK_NAME:
                r.hasSubtaskName = takeText(v, r.subtaskName, sizeof(r.subtaskName), &r.subtaskNameTruncated);
                return true;
            case K_TASK_ID:
                // A number or a string of digits; one too long to keep whole
                // is left out, and so is anything else, such as 100.0 or a
                // word: compared as text it would name another task. An empty
                // string names no task, as "0" does.
                r.hasTaskId = (v.type == BambuJsonType::String || v.type == BambuJsonType::Number) &&
                              copyText(v, r.taskId, sizeof(r.taskId)) && digitsOnly(r.taskId);
                if (!r.hasTaskId) {
                    r.taskId[0] = '\0';
                    reject();
                }
                return true;
            default: return false;
        }
    }

    void projectField(uint16_t field, const BambuJsonValue& v) {
        BambuReport& r = *report_;
        BambuProject& p = r.project;
        switch (field) {
            case K_RESULT: r.hasResult = takeText(v, r.result, sizeof(r.result)); break;
            case K_URL:    p.hasUrl = takeText(v, p.url, sizeof(p.url), &r.urlTruncated); break;
            case K_PARAM:  p.hasParam = takeText(v, p.param, sizeof(p.param), &r.paramTruncated); break;
            case K_MD5:
                p.hasMd5 = parseHex(v, BambuProject::MD5_LEN) || reject();
                if (p.hasMd5) copyText(v, p.md5, sizeof(p.md5));
                break;
            case K_PLATE_IDX: p.hasPlateIndex = takeInt(v, &p.plateIndex); break;
            case K_USE_AMS:
                p.hasUseAms = v.type == BambuJsonType::True || v.type == BambuJsonType::False || reject();
                p.useAms = v.type == BambuJsonType::True;
                break;
            default: break;
        }
    }

    // print.device.extruder.info[0].snow
    void deviceValue(const BambuJsonScan& scan, size_t depth, const BambuJsonValue& v) {
        if (depth != 6 || scan.key(2) != K_EXTRUDER || scan.key(3) != K_INFO) return;
        if (scan.index(4) != 0 || scan.key(5) != K_SNOW) return;
        int32_t id = 0;
        report_->hasSourceId = (parseInt(v, &id) && id >= 0) || reject();
        if (report_->hasSourceId) report_->sourceId = static_cast<uint32_t>(id);
    }

    // print.ams.tray_exist_bits: up to 16 hex digits.
    void existBits(const BambuJsonValue& v) {
        BambuReport& r = *report_;
        r.hasTrayExistBits = (v.length > 0 && v.length <= 16 && parseHex(v, v.length)) || reject();
        r.trayExistBits = r.hasTrayExistBits ? hexNumber(v.text, v.length) : 0;
    }

    // print.ams.ams[u].id and print.ams.ams[u].tray[s].<field>
    void amsValue(const BambuJsonScan& scan, size_t depth, const BambuJsonValue& v) {
        if (depth == 3 && scan.key(2) == K_TRAY_EXIST_BITS) existBits(v);
        if (depth < 5 || scan.key(2) != K_AMS) return;
        const uint16_t unitIndex = scan.index(3);
        if (unitIndex == BambuJsonScan::NO_INDEX) return;
        if (depth == 5 && scan.key(4) == K_ID) unitId(unitIndex, v);
        const uint16_t slotIndex = scan.index(5);
        if (depth != 7 || scan.key(4) != K_TRAY || slotIndex == BambuJsonScan::NO_INDEX) return;
        BambuReportSlot* slot = slotAt(unitIndex, slotIndex);
        if (slot) slotField(slot, scan.key(6), v);
    }

    BambuReportUnit* unitAt(uint16_t index) {
        BambuReport& r = *report_;
        if (index != unitIndex_) {
            closeUnit();
            unitIndex_ = index;
            unitIdSeen_ = false;
            unitKept_ = r.unitCount < BambuReport::MAX_UNITS;
            if (unitKept_) memset(&r.units[r.unitCount++], 0, sizeof(BambuReportUnit));
            else r.unitsDropped++;
        }
        return unitKept_ ? &r.units[r.unitCount - 1] : nullptr;
    }

    BambuReportSlot* slotAt(uint16_t unitIndex, uint16_t index) {
        BambuReportUnit* unit = unitAt(unitIndex);
        if (!unit) return nullptr;
        if (index != slotIndex_) {
            closeSlot();
            slotIndex_ = index;
            slotIdSeen_ = false;
            slotKept_ = unit->slotCount < BambuReportUnit::MAX_SLOTS;
            if (slotKept_) memset(&unit->slots[unit->slotCount++], 0, sizeof(BambuReportSlot));
            else report_->slotsDropped++;
        }
        return slotKept_ ? &unit->slots[unit->slotCount - 1] : nullptr;
    }

    void unitId(uint16_t unitIndex, const BambuJsonValue& v) {
        BambuReportUnit* unit = unitAt(unitIndex);
        if (!unit) return;
        int32_t id = 0;
        unitIdSeen_ = (parseInt(v, &id) && id >= 0 && id <= 255) || reject();
        unit->id = static_cast<uint8_t>(id);
    }

    void slotField(BambuReportSlot* slot, uint16_t field, const BambuJsonValue& v) {
        const uint32_t rejectedBefore = report_->fieldsRejected;
        int32_t id = 0;
        switch (field) {
            case K_ID:
                slotIdSeen_ = (parseInt(v, &id) && id >= 0 && id <= 255) || reject();
                slot->index = static_cast<uint8_t>(id);
                break;
            case K_TRAY_TYPE:
                slot->hasType = takeText(v, slot->type, sizeof(slot->type), &slot->typeTruncated);
                slot->loaded = slot->hasType && slot->type[0] != '\0';
                break;
            case K_TRAY_COLOR:
                slot->hasColor = parseHex(v, 8) || reject();
                if (slot->hasColor) slot->color = static_cast<uint32_t>(hexNumber(v.text, 8));
                break;
            case K_TRAY_INFO_IDX: slot->hasInfoIdx = takeText(v, slot->infoIdx, sizeof(slot->infoIdx)); break;
            case K_STATE:         slot->hasState = takeInt(v, &slot->state); break;
            case K_REMAIN:        slot->hasRemain = takeInt(v, &slot->remain); break;
            default: return;
        }
        if (field == K_ID) return;
        const uint8_t bit = static_cast<uint8_t>(1u << (field - K_TRAY_TYPE));
        if (report_->fieldsRejected != rejectedBefore) slot->rejected |= bit;
        else slot->rejected &= static_cast<uint8_t>(~bit);
    }

    static uint64_t hexNumber(const char* hex, size_t digits) {
        uint64_t n = 0;
        for (size_t i = 0; i < digits; i++) {
            n = (n << 4) | static_cast<uint64_t>(BambuJsonScan::hexValue(hex[i]));
        }
        return n;
    }

    // A slot without an id, or with the id of an earlier slot of its unit,
    // cannot be told apart from that slot and is dropped.
    void closeSlot() {
        if (slotIndex_ == BambuJsonScan::NO_INDEX) return;
        const bool kept = slotKept_;
        const bool idSeen = slotIdSeen_;
        slotIndex_ = BambuJsonScan::NO_INDEX;
        slotKept_ = slotIdSeen_ = false;
        if (!kept) return;
        BambuReportUnit& unit = report_->units[report_->unitCount - 1];
        bool keep = idSeen;
        for (size_t i = 0; keep && i + 1 < unit.slotCount; i++) {
            keep = unit.slots[i].index != unit.slots[unit.slotCount - 1].index;
        }
        if (keep) return;
        unit.slotCount--;
        report_->slotsDropped++;
    }

    void closeUnit() {
        closeSlot();
        if (unitIndex_ == BambuJsonScan::NO_INDEX || !unitKept_) return;
        BambuReport& r = *report_;
        bool keep = unitIdSeen_;
        for (size_t i = 0; keep && i + 1 < r.unitCount; i++) {
            keep = r.units[i].id != r.units[r.unitCount - 1].id;
        }
        if (keep) return;
        r.unitCount--;
        r.unitsDropped++;
    }

    // No unit is being filled, and no flag speaks for one.
    void forgetUnit() {
        unitIndex_ = slotIndex_ = BambuJsonScan::NO_INDEX;
        unitKept_ = unitIdSeen_ = slotKept_ = slotIdSeen_ = false;
    }

    // print.ams_mapping[i]: a flat index, -1 for a filament the print does not use.
    void flatValue(uint16_t index, const BambuJsonValue& v) {
        if (index == BambuJsonScan::NO_INDEX) return;
        if (flatSeen_ <= index) flatSeen_ = static_cast<size_t>(index) + 1;
        if (index >= BambuProject::MAX_FILAMENTS) return;
        int32_t flat = 0;
        flatSlots_[index] = takeInt(v, &flat) ? BambuTray::fromFlatIndex(flat) : BambuTray::none();
    }

    // print.ams_mapping2[i].ams_id and .slot_id: 255 and 255 for an unused filament.
    void pairValue(uint16_t index, uint16_t field, const BambuJsonValue& v) {
        if (index == BambuJsonScan::NO_INDEX || (field != K_AMS_ID && field != K_SLOT_ID)) return;
        if (pairSeen_ <= index) pairSeen_ = static_cast<size_t>(index) + 1;
        if (index >= BambuProject::MAX_FILAMENTS) return;
        int32_t n = 0;
        const bool inRange = takeInt(v, &n) && n >= 0 && n <= 255;
        (field == K_AMS_ID ? pairAms_ : pairSlot_)[index] = inRange ? static_cast<int16_t>(n) : int16_t{-1};
    }
};

#endif // BAMBU_REPORT_H
