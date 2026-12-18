// Print follow tests — #389. The monitor, the tray links, the share history,
// the feed swaps and the usage tracker wired the way BambuManager wires them,
// fed with printer messages, settled into grams per spool.
#include "BambuFeedSwaps.h"
#include "BambuPrintMonitor.h"
#include "BambuSpoolShares.h"
#include "BambuTrayLinks.h"
#include "BambuUsageTracker.h"
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

static bool near(double a, double b) { return std::fabs(a - b) <= 1e-4; }

static const BambuSlot T1 = BambuTray::fromMapping2(0, 0);
static const BambuSlot T2 = BambuTray::fromMapping2(0, 1);
static const BambuSlot T3 = BambuTray::fromMapping2(0, 2);
static const BambuSlot T4 = BambuTray::fromMapping2(0, 3);
static const BambuSlot T5 = BambuTray::fromMapping2(1, 0);

using Grams = std::map<std::string, double>;

// BambuManager's handling of the events, without the tasks, the lock and NVS.
class Follow {
public:
    explicit Follow(bool tableAtStart = true) : monitor_(&onEvent, this), tableAtStart_(tableAtStart) {}

    void link(const BambuSlot& slot, const char* uid) {
        links_.onScan(uid, 1, 0);
        links_.onTrayFilled(slot, 0);
    }
    void scan(const char* uid) { links_.onScan(uid, 1, 0); }

    void send(const std::string& json) {
        parser_.begin(&report_);
        parser_.feed(json.data(), json.size());
        parser_.finish();
        monitor_.update(report_);
    }

    void setRows(const std::vector<BambuUsageRow>& rows) { rows_ = rows; }

    // What each spool is booked, as prepareBookings splits it; "" is no spool.
    Grams settle() {
        if (!tableAtStart_) beginTable();
        if (finished_) tracker_.onFinished();
        if (stopped_) tracker_.onStopped(stopLayer_);
        Grams out;
        for (size_t i = 0; i < tracker_.trayCount(); i++) {
            const BambuSlot slot = tracker_.tray(i);
            const float lost = shares_.split(tracker_, slot, tracker_.trayGrams(i), links_.spoolFor(slot),
                                             [&](const BambuSpool& spool, float g) { out[spool.uid] += g; });
            if (lost > 0.0f) out["?"] += lost;
        }
        if (tracker_.unmappedGrams() > 0.0f) out["unmapped"] += tracker_.unmappedGrams();
        if (tracker_.uncertainGrams() > 0.0f) out["?"] += tracker_.uncertainGrams();
        return out;
    }

    const BambuFeedSwaps& swaps() const { return swaps_; }
    // The layer the job was stopped at, -1 when it was not stopped.
    int32_t stoppedAt() const { return stopped_ ? stopLayer_ : -1; }

private:
    BambuReportParser parser_;
    BambuReport report_;
    BambuPrintMonitor monitor_;
    bool tableAtStart_;
    BambuTrayLinks links_;
    BambuSpoolShares shares_;
    BambuFeedSwaps swaps_;
    BambuUsageTracker tracker_;
    BambuProject project_ = {};
    std::vector<BambuUsageRow> rows_;
    bool finished_ = false;
    bool stopped_ = false;
    int32_t stopLayer_ = 0;
    bool following_ = false;

    void beginTable() {
        tracker_.begin(rows_.data(), rows_.size(), project_.filamentSlots, project_.filamentCount, &swaps_);
        tracker_.onLayer(monitor_.jobLayer());
    }

    static bool busy(BambuGcodeState s) {
        return s == BambuGcodeState::Prepare || s == BambuGcodeState::Running || s == BambuGcodeState::Pause;
    }

    bool reportEndsPrint() const {
        return monitor_.jobActive() && report_.hasGcodeState && report_.gcodeState != BambuGcodeState::Unknown &&
               !busy(report_.gcodeState);
    }

    void linksChanged(const BambuTrayLinks& before) {
        if (!following_) return;
        const int32_t layer =
            finished_ || stopped_ || reportEndsPrint() ? BambuSpoolShares::AFTER_END : monitor_.layerNow();
        shares_.noteChanges(before, links_, layer);
    }

    static void onEvent(void* self, const BambuPrintEvent& e) { static_cast<Follow*>(self)->handle(e); }

    void handle(const BambuPrintEvent& e) {
        switch (e.type) {
            case BambuPrintEventType::JobStarted:
                project_ = e.job->project;
                following_ = true;
                shares_.clear();
                swaps_.clear();
                if (tableAtStart_) beginTable();
                break;
            case BambuPrintEventType::LayerChanged:
                if (tableAtStart_) tracker_.onLayer(e.layer);
                break;
            case BambuPrintEventType::JobFinished:
                if (!stopped_) finished_ = true;
                break;
            case BambuPrintEventType::JobStopped:
                if (!finished_ && !stopped_) {
                    stopped_ = true;
                    stopLayer_ = e.layer;
                }
                break;
            case BambuPrintEventType::SpoolRemoved: {
                const BambuTrayLinks before = links_;
                links_.onTrayEmptied(e.slot, 0);
                linksChanged(before);
                break;
            }
            case BambuPrintEventType::SpoolInserted: {
                const BambuTrayLinks before = links_;
                links_.onTrayFilled(e.slot, 0);
                linksChanged(before);
                break;
            }
            case BambuPrintEventType::ActiveSourceChanged:
                if (following_ && !finished_ && !stopped_ && monitor_.printingNow()) {
                    swaps_.onFeed(project_.filamentSlots, project_.filamentCount, e.from, e.slot, monitor_.layerNow());
                }
                break;
            default:
                break;
        }
    }
};

static std::string msg(const std::string& fields) { return "{\"print\":{" + fields + "}}"; }
static std::string state(const char* s) { return msg(std::string("\"gcode_state\":\"") + s + "\""); }
static std::string layer(int n) { return msg("\"layer_num\":" + std::to_string(n)); }
static std::string stateLayer(const char* s, int n) {
    return msg(std::string("\"gcode_state\":\"") + s + "\",\"layer_num\":" + std::to_string(n));
}
static std::string snow(unsigned id) { return "\"device\":{\"extruder\":{\"info\":[{\"snow\":" + std::to_string(id) + "}]}}"; }
static std::string source(unsigned id) { return msg(snow(id)); }
static std::string sourceLayer(unsigned id, int n) { return msg(snow(id) + ",\"layer_num\":" + std::to_string(n)); }
// Unit 0 with three PLA slots; bits says which hold a spool.
static std::string trays(const char* bits) {
    return msg(std::string("\"ams\":{\"ams\":[{\"id\":\"0\",\"tray\":[{\"id\":\"0\",\"tray_type\":\"PLA\"},"
                           "{\"id\":\"1\",\"tray_type\":\"PLA\"},{\"id\":\"2\",\"tray_type\":\"PLA\"}]}],"
                           "\"tray_exist_bits\":\"") + bits + "\"}");
}
static std::string project(const char* mapping, const char* taskId = nullptr) {
    return msg(std::string("\"command\":\"project_file\",\"result\":\"SUCCESS\",\"url\":\"ftp://a/b.3mf\","
                           "\"param\":\"Metadata/plate_1.gcode\",\"subtask_name\":\"Cube\",") +
               (taskId ? std::string("\"task_id\":\"") + taskId + "\"," : std::string()) + "\"ams_mapping\":" + mapping);
}
static std::string task(const char* id, const char* s, int n) {
    return msg(std::string("\"task_id\":\"") + id + "\",\"gcode_state\":\"" + s + "\",\"layer_num\":" +
               std::to_string(n));
}

static std::string show(const Grams& g) {
    std::string out;
    for (const auto& kv : g) {
        char buf[64];
        snprintf(buf, sizeof(buf), " %s=%.2f", kv.first.empty() ? "nobody" : kv.first.c_str(), kv.second);
        out += buf;
    }
    return out;
}

static bool is(const Grams& got, const Grams& want) {
    bool ok = got.size() == want.size();
    for (const auto& kv : want) {
        const auto it = got.find(kv.first);
        if (it == got.end() || !near(it->second, kv.second)) ok = false;
    }
    if (!ok) printf("  got:%s\n", show(got).c_str());
    return ok;
}

// Five layers, 1 g each, all filament 0.
static std::vector<BambuUsageRow> oneFilament() {
    return {{0, 0, 1.0f}, {1, 0, 1.0f}, {2, 0, 1.0f}, {3, 0, 1.0f}, {4, 0, 1.0f}};
}

static void startPrint(Follow& f, const char* mapping) {
    f.send(project(mapping));
    f.send(state("PREPARE"));
    f.send(stateLayer("RUNNING", 1));
}

// Review finding B: a spool taken out in the report that also reaches layer 3.
static void testSwapInPauseReport() {
    Follow f;
    f.setRows(oneFilament());
    f.send(trays("7"));
    f.send(source(0x0000));
    f.link(T1, "0A");
    startPrint(f, "[0]");
    f.send(layer(2));
    f.send(msg("\"gcode_state\":\"PAUSE\",\"layer_num\":3,\"ams\":{\"tray_exist_bits\":\"6\"}"));
    f.scan("0B");
    f.send(trays("7"));
    f.send(stateLayer("RUNNING", 4));
    f.send(layer(5));
    f.send(state("FINISH"));
    CHECK(is(f.settle(), {{"0A", 2.0}, {"0B", 3.0}}),
          "spool A out at the pause that reaches layer 3, B in: A 2 g, B 3 g, nothing lost");
}

static void testSwapAfterLayerReport() {
    Follow f;
    f.setRows(oneFilament());
    f.send(trays("7"));
    f.link(T1, "0A");
    startPrint(f, "[0]");
    f.send(layer(2));
    f.send(layer(3));
    f.send(msg("\"gcode_state\":\"PAUSE\",\"ams\":{\"tray_exist_bits\":\"6\"}"));
    f.scan("0B");
    f.send(trays("7"));
    f.send(stateLayer("RUNNING", 4));
    f.send(state("FINISH"));
    CHECK(is(f.settle(), {{"0A", 2.0}, {"0B", 3.0}}), "the same swap in a report of its own splits the same way");
}

static void testRemovedInEndingReport() {
    Follow f;
    f.setRows(oneFilament());
    f.send(trays("7"));
    f.link(T1, "0A");
    startPrint(f, "[0]");
    f.send(layer(5));
    f.send(msg("\"gcode_state\":\"FINISH\",\"layer_num\":6,\"ams\":{\"tray_exist_bits\":\"6\"}"));
    CHECK(is(f.settle(), {{"0A", 5.0}}), "a spool taken out in the report that ends the print keeps every gram");
}

// Review finding A: the AMS goes on from a backup tray.
static void testBackupTray(bool tableAtStart, const char* what) {
    Follow f(tableAtStart);
    f.setRows(oneFilament());
    f.send(trays("7"));
    f.send(source(0x0000));
    f.link(T1, "0A");
    f.link(T2, "0B");
    startPrint(f, "[0]");
    f.send(layer(2));
    f.send(sourceLayer(0xFFFF, 3));
    f.send(source(0x0001));
    f.send(layer(4));
    f.send(layer(5));
    f.send(state("FINISH"));
    CHECK(f.swaps().count() == 1, what);
    CHECK(is(f.settle(), {{"0A", 2.0}, {"0B", 3.0}}), "after the switch at layer 3 the backup tray's spool gets the rest");
}

// Review of 1d51530: a report whose layer_num goes back, then a switch to a
// backup tray. Rows 0 to 3 were booked at layer 5 when the table was there;
// the switch must not cut below them, or a late table would split the grams
// another way.
static void testLayerGoesBack(bool tableAtStart, const char* what) {
    Follow f(tableAtStart);
    f.setRows(oneFilament());
    f.send(trays("7"));
    f.send(source(0x0000));
    f.link(T1, "0A");
    f.link(T2, "0B");
    startPrint(f, "[0]");
    f.send(layer(5));
    f.send(sourceLayer(0xFFFF, 3));
    f.send(source(0x0001));
    f.send(state("FINISH"));
    CHECK(f.swaps().count() == 1 && is(f.settle(), {{"0A", 4.0}, {"0B", 1.0}}), what);
}

static void testBackupAndBack() {
    Follow f;
    f.setRows(oneFilament());
    f.send(trays("7"));
    f.send(source(0x0000));
    f.link(T1, "0A");
    f.link(T2, "0B");
    startPrint(f, "[0]");
    f.send(layer(2));
    f.send(sourceLayer(0x0001, 3));
    f.send(sourceLayer(0x0000, 4));
    f.send(layer(5));
    f.send(state("FINISH"));
    CHECK(is(f.settle(), {{"0A", 4.0}, {"0B", 1.0}}), "a switch back to the planned tray is a swap as well");
}

static void testBackupLinkChange() {
    // A runs out and the printer goes on from B; the empty A spool is then
    // taken out. A keeps what it fed, B gets the rest, nothing is lost.
    Follow f;
    f.setRows(oneFilament());
    f.send(trays("7"));
    f.send(source(0x0000));
    f.link(T1, "0A");
    f.link(T2, "0B");
    startPrint(f, "[0]");
    f.send(layer(2));
    f.send(sourceLayer(0x0001, 3));
    f.send(msg("\"layer_num\":4,\"ams\":{\"tray_exist_bits\":\"6\"}"));
    f.send(layer(5));
    f.send(state("FINISH"));
    CHECK(is(f.settle(), {{"0A", 2.0}, {"0B", 3.0}}), "the empty planned spool taken out later changes nothing");
}

static void testMultiColour() {
    Follow f;
    // Filament 0 on T1, filament 1 on T2, both on every layer.
    f.setRows({{0, 0, 1.0f}, {0, 1, 10.0f}, {1, 0, 1.0f}, {1, 1, 10.0f}, {2, 0, 1.0f}, {2, 1, 10.0f}});
    f.send(trays("7"));
    f.send(source(0x0000));
    f.link(T1, "0A");
    f.link(T2, "0B");
    f.link(T3, "0C");
    startPrint(f, "[0,1]");
    for (int n = 1; n <= 3; n++) {
        f.send(sourceLayer(0x0001, n));
        f.send(source(0xFFFF));
        f.send(source(0x0000));
    }
    f.send(state("FINISH"));
    CHECK(f.swaps().count() == 0, "moving between the planned trays of a multi-colour print is no swap");
    CHECK(is(f.settle(), {{"0A", 3.0}, {"0B", 30.0}}), "each planned tray keeps its filament's grams");
}

static void testMultiColourBackup() {
    Follow f;
    f.setRows({{0, 0, 1.0f}, {0, 1, 10.0f}, {1, 0, 1.0f}, {1, 1, 10.0f}, {2, 0, 1.0f}, {2, 1, 10.0f}});
    f.send(trays("7"));
    f.send(source(0x0000));
    f.link(T1, "0A");
    f.link(T2, "0B");
    f.link(T3, "0C");
    startPrint(f, "[0,1]");
    f.send(source(0x0001));
    f.send(sourceLayer(0x0000, 2));
    f.send(source(0x0002));  // T1 ran out: T3 takes over filament 0
    f.send(source(0x0001));
    f.send(sourceLayer(0x0002, 3));
    f.send(source(0x0001));
    f.send(state("FINISH"));
    CHECK(f.swaps().count() == 1, "only the switch to the tray no filament had is a swap");
    CHECK(is(f.settle(), {{"0A", 1.0}, {"0B", 30.0}, {"0C", 2.0}}),
          "the backup tray takes filament 0 from layer 2 on, filament 1 stays where it was");
}

// Filament 0 on T1 runs out and T3 takes over; filament 1 on T2 prints; T1
// is refilled and filament 0 goes back to it. T1 takes filament 0 back, not
// filament 1 from T2.
static void testRefilledPlannedTray(bool tableAtStart, const char* what) {
    Follow f(tableAtStart);
    // Filament 0: 1 g a layer, filament 1: 10 g a layer, six layers.
    std::vector<BambuUsageRow> rows;
    for (uint16_t n = 0; n < 6; n++) {
        rows.push_back({n, 0, 1.0f});
        rows.push_back({n, 1, 10.0f});
    }
    f.setRows(rows);
    f.send(trays("7"));
    f.send(source(0x0000));
    f.link(T1, "0A");
    f.link(T2, "0B");
    f.link(T3, "0C");
    startPrint(f, "[0,1]");
    f.send(source(0x0001));
    f.send(sourceLayer(0x0000, 2));
    f.send(source(0x0002));               // T1 ran out at layer 2: T3 takes filament 0
    f.send(sourceLayer(0x0001, 3));       // filament 1 on T2
    f.send(sourceLayer(0x0000, 4));       // T1 refilled: filament 0 back on T1
    f.send(source(0x0001));
    f.send(sourceLayer(0x0000, 5));
    f.send(source(0x0001));
    f.send(sourceLayer(0x0000, 6));
    f.send(source(0x0001));
    f.send(state("FINISH"));
    CHECK(f.swaps().count() == 2, what);
    // Filament 0: table layer 0 on T1, layers 1 and 2 on T3, layers 3 to 5 on T1.
    CHECK(is(f.settle(), {{"0A", 4.0}, {"0B", 60.0}, {"0C", 2.0}}),
          "the refilled planned tray takes its own filament back; the other filament stays on its tray");
}

// Review: a switch in the report that first shows the print running, with no
// PREPARE before it, belongs to the print.
static void testSwitchInFirstBusyReport(bool tableAtStart, const char* what) {
    Follow f(tableAtStart);
    f.setRows(oneFilament());
    f.send(trays("7"));
    f.send(source(0x0000));
    f.link(T1, "0A");
    f.link(T3, "0C");
    f.send(project("[0]"));
    f.send(msg("\"gcode_state\":\"RUNNING\",\"layer_num\":3," + snow(0x0002)));
    f.send(layer(4));
    f.send(layer(5));
    f.send(state("FINISH"));
    CHECK(f.swaps().count() == 1, what);
    CHECK(is(f.settle(), {{"0A", 2.0}, {"0C", 3.0}}), "the planned tray gets layers 1 and 2, the backup the rest");
}

// Two filaments on T1 switch between T1 and T3 until the history is full.
static void testSwitchHistoryFull(bool tableAtStart, const char* what) {
    Follow f(tableAtStart);
    std::vector<BambuUsageRow> rows;
    for (uint16_t n = 0; n < 6; n++) {
        rows.push_back({n, 0, 1.0f});
        rows.push_back({n, 1, 1.0f});
    }
    f.setRows(rows);
    f.send(trays("7"));
    f.send(source(0x0000));
    f.link(T1, "0A");
    f.link(T3, "0C");
    startPrint(f, "[0,0]");
    f.send(sourceLayer(0x0002, 2));
    f.send(sourceLayer(0x0000, 3));
    f.send(sourceLayer(0x0002, 4));
    f.send(sourceLayer(0x0000, 5));
    f.send(sourceLayer(0x0002, 6));  // no room left: both filaments uncertain from table layer 5
    f.send(state("FINISH"));
    CHECK(f.swaps().count() == BambuFeedSwaps::MAX_SWAPS && f.swaps().dropped(), what);
    CHECK(is(f.settle(), {{"0A", 6.0}, {"0C", 4.0}, {"?", 2.0}}),
          "known switches are booked, the grams after the one that found no room go to nobody");
}

// Nine filaments on T1: one switch needs more room than there is, so none of it is kept.
static void testSwitchTooBig(bool tableAtStart, const char* what) {
    Follow f(tableAtStart);
    std::vector<BambuUsageRow> rows;
    for (uint16_t n = 0; n < 5; n++) {
        for (uint8_t fil = 0; fil < 9; fil++) rows.push_back({n, fil, 1.0f});
    }
    f.setRows(rows);
    f.send(trays("7"));
    f.send(source(0x0000));
    f.link(T1, "0A");
    f.link(T3, "0C");
    startPrint(f, "[0,0,0,0,0,0,0,0,0]");
    f.send(layer(2));
    f.send(sourceLayer(0x0002, 3));
    f.send(layer(4));
    f.send(layer(5));
    f.send(state("FINISH"));
    CHECK(f.swaps().count() == 0 && f.swaps().dropped(), what);
    CHECK(is(f.settle(), {{"0A", 18.0}, {"?", 27.0}}), "T1 keeps layers 1 and 2, the rest goes to nobody");
}

// Nine filaments on T1, 1 g a layer each, filament 9 on T2, 10 g a layer.
static void setNineOnT1(Follow& f) {
    std::vector<BambuUsageRow> rows;
    for (uint16_t n = 0; n < 5; n++) {
        for (uint8_t fil = 0; fil < 9; fil++) rows.push_back({n, fil, 1.0f});
        rows.push_back({n, 9, 10.0f});
    }
    f.setRows(rows);
    f.send(trays("7"));
    f.send(source(0x0000));
    f.link(T1, "0A");
    f.link(T2, "0B");
    f.link(T3, "0C");
    f.link(T4, "0D");
    f.link(T5, "0E");
    startPrint(f, "[0,0,0,0,0,0,0,0,0,1]");
}

// After a switch that found no room (T1 onto T3 at layer 3), every filament's
// grams from table layer 2 on go to nobody; nothing is booked on a tray that
// did not feed it. Colour changes onto T3 follow.
static void testFrozenThenColourChanges(bool tableAtStart, const char* what) {
    Follow f(tableAtStart);
    setNineOnT1(f);
    f.send(source(0x0001));
    f.send(sourceLayer(0x0000, 2));
    f.send(source(0x0001));
    f.send(sourceLayer(0x0000, 3));
    f.send(source(0x0002));  // T1 ran out: nine filaments to T3, no room
    f.send(source(0x0001));
    f.send(sourceLayer(0x0002, 4));  // T3 prints across the layer change
    f.send(sourceLayer(0x0001, 5));
    f.send(source(0x0002));
    f.send(state("FINISH"));
    CHECK(f.swaps().count() == 0 && f.swaps().dropped(), what);
    CHECK(is(f.settle(), {{"0A", 18.0}, {"0B", 20.0}, {"?", 57.0}}),
          "T1 and T2 keep layers 1 and 2, the rest goes to nobody");
}

// Review: after the frozen T1 -> T3, a T3 -> T5 backup and colour changes
// T5 -> T2 -> T5 move nothing.
static void testFrozenThenBackup(bool tableAtStart, const char* what) {
    Follow f(tableAtStart);
    setNineOnT1(f);
    f.send(source(0x0001));
    f.send(sourceLayer(0x0000, 2));
    f.send(source(0x0001));
    f.send(sourceLayer(0x0000, 3));
    f.send(source(0x0002));  // T1 ran out: nine filaments to T3, no room
    f.send(source(0x0001));
    f.send(sourceLayer(0x0002, 4));
    f.send(source(0x0100));  // T3 ran out: T5
    f.send(source(0x0001));
    f.send(sourceLayer(0x0100, 5));
    f.send(source(0x0001));
    f.send(state("FINISH"));
    CHECK(f.swaps().count() == 0, what);
    CHECK(is(f.settle(), {{"0A", 18.0}, {"0B", 20.0}, {"?", 57.0}}),
          "no grams go to T3 or T5, the rest goes to nobody");
}

// Review: filament 9 went from T2 to backup T4, then T1's nine filaments
// found no room; T2 coming back after that moves nothing.
static void testFrozenThenReturn(bool tableAtStart, const char* what) {
    Follow f(tableAtStart);
    setNineOnT1(f);
    f.send(source(0x0001));
    f.send(sourceLayer(0x0003, 2));  // T2 ran out: T4 takes filament 9
    f.send(source(0x0000));
    f.send(sourceLayer(0x0002, 3));  // T1 ran out: nine filaments to T3, no room
    f.send(source(0x0001));          // T2 refilled
    f.send(sourceLayer(0x0002, 4));
    f.send(sourceLayer(0x0001, 5));
    f.send(state("FINISH"));
    CHECK(f.swaps().count() == 1 && f.swaps().dropped(), what);
    CHECK(is(f.settle(), {{"0A", 18.0}, {"0B", 10.0}, {"0D", 10.0}, {"?", 57.0}}),
          "the swap before the freeze stands, everything after the cut goes to nobody");
}

// Review: the scanner loses the printer during print A (task 111) at layer 2;
// A is cancelled and print B (task 222) runs and finishes meanwhile. The first
// report after the reconnect is B's FINISH: A is stopped at its last layer
// seen, nothing of B is booked.
static void testOtherTaskAfterReconnect(bool tableAtStart, const char* what) {
    Follow f(tableAtStart);
    f.setRows(oneFilament());
    f.send(trays("7"));
    f.link(T1, "0A");
    f.send(task("110", "FINISH", 40));
    f.send(project("[0]", "111"));
    f.send(task("110", "FINISH", 40));  // the print before, repeated after project_file
    f.send(task("111", "PREPARE", 40));
    f.send(task("111", "RUNNING", 1));
    f.send(task("111", "RUNNING", 2));
    f.send(task("222", "FINISH", 7));
    f.send(task("222", "FINISH", 7));
    f.send(task("333", "RUNNING", 3));
    f.send(task("333", "FINISH", 9));
    CHECK(f.stoppedAt() == 2, what);
    CHECK(is(f.settle(), {{"0A", 2.0}}), "A books its layers 1 and 2, B and later prints nothing");
}

static void testSameTaskOrNone() {
    Follow same;
    same.setRows(oneFilament());
    same.send(trays("7"));
    same.link(T1, "0A");
    same.send(project("[0]", "111"));
    same.send(task("111", "RUNNING", 1));
    same.send(task("111", "RUNNING", 3));
    same.send(task("111", "FINISH", 5));
    CHECK(is(same.settle(), {{"0A", 5.0}}), "reports of the job's own task finish it as before");

    Follow none;
    none.setRows(oneFilament());
    none.send(trays("7"));
    none.link(T1, "0A");
    none.send(project("[0]"));
    none.send(task("222", "RUNNING", 1));
    none.send(task("222", "RUNNING", 3));
    none.send(task("222", "FINISH", 5));
    CHECK(is(none.settle(), {{"0A", 5.0}}), "a job whose project_file named no task keeps the old behaviour");

    Follow zero;
    zero.setRows(oneFilament());
    zero.send(trays("7"));
    zero.link(T1, "0A");
    zero.send(project("[0]", "111"));
    zero.send(task("111", "RUNNING", 2));
    zero.send(task("0", "RUNNING", 4));
    zero.send(task("111", "FINISH", 5));
    CHECK(is(zero.settle(), {{"0A", 5.0}}), "a report with task 0 names no task");

    Follow neverBusy;
    neverBusy.setRows(oneFilament());
    neverBusy.send(trays("7"));
    neverBusy.link(T1, "0A");
    neverBusy.send(project("[0]", "111"));
    neverBusy.send(task("222", "RUNNING", 30));
    neverBusy.send(task("222", "FINISH", 40));
    CHECK(neverBusy.stoppedAt() == 0 && is(neverBusy.settle(), {}),
          "a job not seen busy is stopped by another task running, with nothing booked");
}

static void testNoSwapOutsidePrinting() {
    Follow f;
    f.setRows(oneFilament());
    f.send(trays("7"));
    f.send(source(0x0002));
    f.link(T1, "0A");
    f.send(project("[0]"));
    f.send(state("PREPARE"));
    f.send(source(0x0001));  // still preparing
    f.send(source(0x0000));
    f.send(stateLayer("RUNNING", 1));
    f.send(layer(5));
    f.send(state("FINISH"));
    f.send(source(0x0002));  // after the end
    CHECK(f.swaps().count() == 0, "source changes before the print runs or after it ended move nothing");
    CHECK(is(f.settle(), {{"0A", 5.0}}), "the planned tray keeps the whole print");
}

static void testSwapRules() {
    const BambuSlot planned[] = {T1, T1, T2, BambuTray::none()};
    BambuFeedSwaps swaps;
    CHECK(swaps.onFeed(planned, 4, T1, T2, 3) == 0, "a tray another filament is planned on takes nothing");
    CHECK(swaps.onFeed(planned, 4, BambuTray::none(), T3, 3) == 0, "with no tray fed before nothing moves");
    CHECK(swaps.onFeed(planned, 4, T1, T3, 3) == 2, "every filament of the tray fed from moves");
    CHECK(BambuTray::same(swaps.trayFor(0, T1, 1), T1) && BambuTray::same(swaps.trayFor(0, T1, 2), T3) &&
              BambuTray::same(swaps.trayFor(1, T1, 9), T3) && BambuTray::same(swaps.trayFor(2, T2, 9), T2),
          "from table layer 2 on when layer 3 prints");
    CHECK(swaps.onFeed(planned, 4, T3, T1, 0) == 2 && BambuTray::same(swaps.trayFor(0, T1, 5), T1) &&
              BambuTray::same(swaps.trayFor(0, T1, 0), T1),
          "a later swap wins, and before the first layer it covers the whole table");

    BambuFeedSwaps back;
    back.onFeed(planned, 4, T1, T3, 2);
    CHECK(back.onFeed(planned, 4, T2, T1, 4) == 2 && BambuTray::same(back.trayFor(0, T1, 3), T1) &&
              BambuTray::same(back.trayFor(2, T2, 3), T2),
          "a planned tray fed again takes back its own filaments, not those of the tray fed last");
    BambuFeedSwaps unknown;
    unknown.onFeed(planned, 4, T1, T3, 2);
    CHECK(unknown.onFeed(planned, 4, BambuTray::none(), T1, 3) == 2, "also with no tray known to have fed before");

    BambuFeedSwaps full;
    for (size_t i = 0; i < BambuFeedSwaps::MAX_SWAPS; i++) full.onFeed(planned, 1, i % 2 ? T3 : T1, i % 2 ? T1 : T3, 2);
    CHECK(full.count() == BambuFeedSwaps::MAX_SWAPS && !full.dropped(), "the list fills up");
    CHECK(full.onFeed(planned, 1, T1, T3, 4) == 0 && full.dropped() && full.uncertain(3) && !full.uncertain(2) &&
              !full.trayFor(0, T1, 3).valid && BambuTray::same(full.trayFor(0, T1, 2), T1) &&
              !full.trayFor(2, T2, 3).valid && BambuTray::same(full.trayFor(2, T2, 2), T2),
          "a switch with no room makes every filament uncertain from its cut on");
    CHECK(full.onFeed(planned, 1, T3, T1, 5) == 0 && full.onFeed(planned, 3, T2, T4, 5) == 0 &&
              full.count() == BambuFeedSwaps::MAX_SWAPS,
          "no later switch is noted");
    full.clear();
    CHECK(!full.dropped() && !full.uncertain(9) && full.count() == 0, "clear ends the freeze");
}

static void testTrackerWithSwaps() {
    const BambuSlot planned[] = {T1};
    const std::vector<BambuUsageRow> rows = oneFilament();
    BambuFeedSwaps swaps;
    BambuUsageTracker t;
    t.begin(rows.data(), rows.size(), planned, 1, &swaps);
    t.onLayer(3);
    swaps.onFeed(planned, 1, T1, T2, 3);
    t.onFinished();
    CHECK(near(t.gramsFor(T1), 2.0) && near(t.gramsFor(T2), 3.0), "rows not yet booked go to the tray that took over");
    CHECK(near(t.gramsBefore(T2, 4), 1.0) && near(t.gramsBefore(T1, 9), 2.0), "the share cuts read the same trays");
}

int main() {
    printf("=== Bambu print follow tests ===\n");
    testSwapInPauseReport();
    testSwapAfterLayerReport();
    testRemovedInEndingReport();
    testBackupTray(true, "a switch to a tray no filament is planned on is a swap");
    testBackupTray(false, "also when the table comes after the print");
    testLayerGoesBack(true, "a layer going back does not move the switch below booked rows");
    testLayerGoesBack(false, "also when the table comes after the print: the same split");
    testBackupAndBack();
    testBackupLinkChange();
    testMultiColour();
    testMultiColourBackup();
    testRefilledPlannedTray(true, "a refilled planned tray takes back its filament");
    testRefilledPlannedTray(false, "also when the table comes after the print");
    testSwitchInFirstBusyReport(true, "a switch in the first busy report is a swap");
    testSwitchInFirstBusyReport(false, "also when the table comes after the print");
    testSwitchHistoryFull(true, "a switch with no room left is dropped whole");
    testSwitchHistoryFull(false, "also when the table comes after the print");
    testSwitchTooBig(true, "a switch bigger than the room is not kept in part");
    testSwitchTooBig(false, "also when the table comes after the print");
    testFrozenThenColourChanges(true, "a switch with no room freezes the print");
    testFrozenThenColourChanges(false, "also when the table comes after the print");
    testFrozenThenBackup(true, "no backup is followed after the freeze");
    testFrozenThenBackup(false, "also when the table comes after the print");
    testFrozenThenReturn(true, "no return is followed after the freeze");
    testFrozenThenReturn(false, "also when the table comes after the print");
    testOtherTaskAfterReconnect(true, "a report of another task stops the job at its last layer seen");
    testOtherTaskAfterReconnect(false, "also when the table comes after the print");
    testSameTaskOrNone();
    testNoSwapOutsidePrinting();
    testSwapRules();
    testTrackerWithSwaps();
    printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
