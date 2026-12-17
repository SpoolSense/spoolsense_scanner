// Bambu print monitor tests — #387. Reports are made the way the firmware
// makes them: JSON through BambuReportParser. The fixtures are messages from a
// P3C; the short messages are hand-written partial updates.
#include "BambuPrintMonitor.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

using Events = std::vector<std::string>;

static Events seen;
static BambuPrintEvent lastEvent;
static BambuPrintMonitor* watched = nullptr;
static int eventFaults = 0;

static void onEvent(void* context, const BambuPrintEvent& e) {
    Events& out = *static_cast<Events*>(context);
    lastEvent = e;
    const bool jobEvent = e.type != BambuPrintEventType::TrayChanged && e.type != BambuPrintEventType::ActiveSourceChanged;
    if (watched && (e.job != nullptr) != jobEvent) eventFaults++;
    if (watched && e.job && e.job != &watched->job()) eventFaults++;
    if ((e.tray != nullptr) != (e.type == BambuPrintEventType::TrayChanged)) eventFaults++;
    switch (e.type) {
        case BambuPrintEventType::JobStarted:  out.push_back("Started"); break;
        case BambuPrintEventType::JobFinished: out.push_back("Finished"); break;
        case BambuPrintEventType::JobStopped:  out.push_back("Stopped(" + std::to_string(e.layer) + ")"); break;
        case BambuPrintEventType::LayerChanged: out.push_back("Layer(" + std::to_string(e.layer) + ")"); break;
        case BambuPrintEventType::TrayChanged:
            out.push_back("Tray(" + std::to_string(e.slot.ams) + "," + std::to_string(e.slot.slot) + ")");
            if (!e.slot.valid || !e.tray || !BambuTray::same(e.tray->slot, e.slot)) eventFaults++;
            break;
        case BambuPrintEventType::ActiveSourceChanged:
            out.push_back(e.slot.valid ? "Source(" + std::to_string(e.slot.ams) + "," + std::to_string(e.slot.slot) + ")"
                                       : "Source(none:" + std::to_string(e.sourceId) + ")");
            break;
    }
    if (e.type != BambuPrintEventType::JobStopped && e.type != BambuPrintEventType::LayerChanged && e.layer != 0) eventFaults++;
}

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

static std::string replaced(std::string text, const std::string& from, const std::string& to) {
    for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
    }
    return text;
}

static bool lastAccepted = false;

// The events one message raised.
static Events send(BambuPrintMonitor& monitor, const std::string& json) {
    static BambuReport report;
    static BambuReportParser parser;
    parser.begin(&report);
    parser.feed(json.data(), json.size());
    parser.finish();
    seen.clear();
    watched = &monitor;
    lastAccepted = monitor.update(report);
    watched = nullptr;
    return seen;
}

static Events sendFile(BambuPrintMonitor& monitor, const char* name) { return send(monitor, readFixture(name)); }

static std::string msg(const std::string& fields) { return "{\"print\":{" + fields + "}}"; }
static std::string state(const char* s) { return msg(std::string("\"gcode_state\":\"") + s + "\""); }
static std::string layer(int n) { return msg("\"layer_num\":" + std::to_string(n)); }
static std::string stateLayer(const char* s, int n) {
    return msg(std::string("\"gcode_state\":\"") + s + "\",\"layer_num\":" + std::to_string(n));
}
static std::string source(unsigned id) {
    return msg("\"device\":{\"extruder\":{\"info\":[{\"snow\":" + std::to_string(id) + "}]}}");
}
static std::string tray(int unit, const std::string& slotFields) {
    return msg("\"ams\":{\"ams\":[{\"id\":\"" + std::to_string(unit) + "\",\"tray\":[{" + slotFields + "}]}]}");
}
static std::string project(const char* url = "ftp://a/b.3mf", const char* result = "SUCCESS") {
    return msg(std::string("\"command\":\"project_file\",\"result\":\"") + result + "\",\"url\":\"" + url +
               "\",\"param\":\"Metadata/plate_2.gcode\",\"md5\":\"00112233445566778899aabbccddeeff\","
               "\"subtask_name\":\"Cube\",\"plate_idx\":\"2\",\"use_ams\":true,\"ams_mapping\":[1,-1,4]");
}

static bool is(const Events& got, const Events& want) {
    if (got == want) return true;
    printf("  got:");
    for (const std::string& e : got) printf(" %s", e.c_str());
    printf("\n");
    return false;
}

static const Events NOTHING = {};

static void testRealPrint() {
    BambuPrintMonitor m(&onEvent, &seen);
    Events all;
    auto play = [&](const Events& e) { all.insert(all.end(), e.begin(), e.end()); return e; };

    CHECK(!m.hasJob() && !m.jobPending() && !m.jobActive() && !m.runningWithoutJob() && m.trayCount() == 0 &&
          !m.sourceKnown() && !m.activeSource().valid && m.state() == BambuGcodeState::Unknown && m.jobLayer() == 0,
          "a new monitor knows nothing");

    CHECK(is(play(sendFile(m, "status_finished_idle.json")), NOTHING) && lastAccepted,
          "the first status only records: FINISH with no job, eleven trays, a source");
    CHECK(m.state() == BambuGcodeState::Finish && !m.runningWithoutJob() && !m.hasJob() && m.trayCount() == 11 &&
          m.totalLayers() == 111 && m.percent() == 100,
          "state, trays and progress are known after it");
    CHECK(m.sourceKnown() && m.activeSource().valid && m.activeSource().ams == 33 && m.activeSource().slot == 6,
          "the source is unit 33 slot 6");
    const BambuTrayState* white = m.findTray(0, 2);
    CHECK(white && white->loaded && strcmp(white->type, "PLA") == 0 && white->hasColor && white->color == 0xFFFFFFFF,
          "unit 0 slot 2 holds white PLA");
    CHECK(m.findTray(0, 3) && !m.findTray(0, 3)->loaded && m.findTray(33, 0) && !m.findTray(33, 0)->loaded &&
          m.findTray(33, 6) && strcmp(m.findTray(33, 6)->type, "ABS") == 0 && !m.findTray(0, 4) && !m.findTray(1, 0),
          "empty slots are known as empty and unknown trays are not found");

    CHECK(is(play(sendFile(m, "project_file.json")), {"Started"}), "project_file starts the job");
    const BambuJob& job = m.job();
    CHECK(lastEvent.type == BambuPrintEventType::JobStarted && lastEvent.job == &job && m.hasJob(),
          "JobStarted carries the job");
    CHECK(strcmp(job.project.url, "https://example.com/users/0/models/0/US0_0_1.3mf?X-Amz-Expires=3600&X-Amz-Signature=0") == 0 &&
          strcmp(job.project.param, "Metadata/plate_1.gcode") == 0 &&
          strcmp(job.project.md5, "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA") == 0 && strcmp(job.subtaskName, "Test+Model") == 0,
          "url, param, md5 and name of the job");
    CHECK(job.project.filamentCount == 9 && job.project.filamentSlots[0].valid && job.project.filamentSlots[0].ams == 33 &&
          job.project.filamentSlots[0].slot == 3 && job.project.filamentSlots[3].valid &&
          job.project.filamentSlots[3].ams == 0 && job.project.filamentSlots[3].slot == 2 &&
          !job.project.filamentSlots[1].valid && !job.project.filamentSlots[8].valid,
          "filament 0 from unit 33 slot 3, filament 3 from unit 0 slot 2");
    CHECK(m.jobPending() && !m.jobActive() && !m.runningWithoutJob(), "the job waits for the printer to get busy");

    const std::string flicker = replaced(readFixture("status_finished_idle.json"), "Test+Model", "Old+Model");
    CHECK(flicker.find("\"subtask_name\":\"Old+Model\"") != std::string::npos &&
          is(play(send(m, flicker)), NOTHING),
          "the old job's name, FINISH and layer 111 coming back raise nothing");
    CHECK(m.jobPending() && strcmp(m.job().subtaskName, "Test+Model") == 0, "the job is still waiting, under its own name");

    CHECK(is(play(sendFile(m, "status_prepare.json")), {"Tray(0,2)"}), "PREPARE: only the tray that became PETG");
    CHECK(lastEvent.tray == m.findTray(0, 2) && strcmp(lastEvent.tray->type, "PETG") == 0 && lastEvent.tray->loaded &&
          lastEvent.tray->color == 0xFFFFFFFF,
          "TrayChanged carries the tray as it is now");
    CHECK(m.jobActive() && !m.jobPending() && m.jobLayer() == 0 && m.percent() == 0,
          "the job runs; layer 111 of the old job is not its layer");

    CHECK(is(play(sendFile(m, "status_running_black_layer13.json")), {"Source(33,3)", "Layer(13)"}), "layer 13, black from unit 33 slot 3");
    CHECK(m.jobLayer() == 13 && m.totalLayers() == 215 && m.percent() == 12 && m.state() == BambuGcodeState::Running &&
          lastEvent.job == &m.job(),
          "progress follows");
    CHECK(is(play(sendFile(m, "status_running_white_layer14.json")), {"Source(0,2)", "Layer(14)"}), "layer 14, white from unit 0 slot 2");
    CHECK(is(play(sendFile(m, "status_running_layer100.json")), {"Source(33,3)", "Layer(100)"}), "layer 100, black again");
    CHECK(is(play(sendFile(m, "status_finish_after_print.json")), {"Source(none:65535)", "Finished"}),
          "FINISH: the filament is pulled back and the job is finished");
    CHECK(lastEvent.type == BambuPrintEventType::JobFinished && lastEvent.job == &m.job() && !m.jobActive() &&
          !m.jobPending() && !m.runningWithoutJob() && m.hasJob() && m.jobLayer() == 100 && !m.activeSource().valid && m.sourceKnown(),
          "after the job: no job runs, the last one can still be read");
    CHECK(is(play(sendFile(m, "status_finish_after_print.json")), NOTHING), "the same status again raises nothing");

    CHECK(is(all, {"Started", "Tray(0,2)", "Source(33,3)", "Layer(13)", "Source(0,2)", "Layer(14)", "Source(33,3)",
                   "Layer(100)", "Source(none:65535)", "Finished"}),
          "the whole print: exactly one JobStarted and one JobFinished");
    CHECK(m.trayCount() == 11 && !m.traysDropped(), "still eleven trays");
}

static void testSecondPrint() {
    BambuPrintMonitor m(&onEvent, &seen);
    sendFile(m, "project_file.json");
    sendFile(m, "status_prepare.json");
    sendFile(m, "status_running_layer100.json");
    CHECK(is(sendFile(m, "status_finish_after_print.json"), {"Source(none:65535)", "Finished"}), "a first print finishes at layer 215");

    CHECK(is(send(m, project("ftp://second")), {"Started"}), "the next project_file starts a second job, with no end event for the first");
    CHECK(strcmp(m.job().project.url, "ftp://second") == 0 && strcmp(m.job().subtaskName, "Cube") == 0 &&
          strcmp(m.job().project.param, "Metadata/plate_2.gcode") == 0 && m.job().project.plateIndex == 2 &&
          m.job().project.filamentCount == 3 && m.job().project.filamentSlots[2].ams == 1 && m.jobLayer() == 0,
          "job() is the new job");
    CHECK(is(sendFile(m, "status_finish_after_print.json"), NOTHING), "FINISH and layer 215 of the first print: nothing");
    CHECK(is(send(m, stateLayer("FAILED", 215)), NOTHING) && is(send(m, stateLayer("IDLE", 215)), NOTHING) && m.jobPending(),
          "nor FAILED or IDLE before the printer got busy");
    CHECK(is(send(m, stateLayer("PREPARE", 215)), NOTHING) && m.jobActive(), "PREPARE with the old layer: the job runs, no layer yet");
    CHECK(is(send(m, stateLayer("RUNNING", 215)), NOTHING), "RUNNING while layer_num still shows the old 215: not believed");
    CHECK(is(send(m, layer(215)), NOTHING) && m.jobLayer() == 0, "and again");
    CHECK(is(send(m, layer(0)), NOTHING), "layer 0 is not a layer");
    CHECK(is(send(m, layer(1)), {"Layer(1)"}), "the first real layer");
    CHECK(is(send(m, layer(2)), {"Layer(2)"}) && is(send(m, layer(215)), {"Layer(215)"}),
          "once it has moved, 215 is this job's layer 215");
    CHECK(is(send(m, state("FINISH")), {"Finished"}), "the second job finishes");
}

static void testStoppedPrint() {
    BambuPrintMonitor m(&onEvent, &seen);
    sendFile(m, "status_finished_idle.json");
    sendFile(m, "project_file.json");
    sendFile(m, "status_prepare.json");
    sendFile(m, "status_running_black_layer13.json");
    CHECK(is(sendFile(m, "status_running_white_layer14.json"), {"Source(0,2)", "Layer(14)"}), "a print reaches layer 14");
    CHECK(is(send(m, stateLayer("FAILED", 14)), {"Stopped(14)"}), "FAILED stops the job at layer 14");
    CHECK(lastEvent.type == BambuPrintEventType::JobStopped && lastEvent.layer == 14 && lastEvent.job == &m.job() &&
          !m.jobActive() && !m.runningWithoutJob(),
          "JobStopped carries the layer and the job");
    CHECK(is(send(m, state("FAILED")), NOTHING) && is(send(m, state("IDLE")), NOTHING) && is(send(m, state("FINISH")), NOTHING),
          "a job ends once: later FAILED, IDLE and FINISH raise nothing");

    BambuPrintMonitor idle(&onEvent, &seen);
    send(idle, project());
    send(idle, stateLayer("RUNNING", 1));
    send(idle, layer(2));
    send(idle, layer(7));
    CHECK(is(send(idle, state("IDLE")), {"Stopped(7)"}), "IDLE stops a running job as well");

    BambuPrintMonitor paused(&onEvent, &seen);
    send(paused, project());
    send(paused, stateLayer("RUNNING", 3));
    CHECK(is(send(paused, state("PAUSE")), NOTHING) && paused.jobActive(), "PAUSE keeps the job");
    CHECK(is(send(paused, layer(4)), {"Layer(4)"}), "a layer change is seen while paused");
    CHECK(is(send(paused, stateLayer("FAILED", 9)), {"Stopped(4)"}),
          "the layer in the stopping message itself is not trusted: the last one seen printing counts");

    BambuPrintMonitor early(&onEvent, &seen);
    send(early, project());
    CHECK(is(send(early, stateLayer("PREPARE", 50)), NOTHING) && early.jobActive(), "a job in PREPARE");
    CHECK(is(send(early, state("FAILED")), {"Stopped(0)"}), "stopped before its first layer: layer 0");

    BambuPrintMonitor finishes(&onEvent, &seen);
    send(finishes, project());
    send(finishes, state("PREPARE"));
    CHECK(is(send(finishes, stateLayer("FINISH", 30)), {"Finished"}) && finishes.jobLayer() == 0,
          "FINISH straight from PREPARE finishes the job; the layer in that message raises nothing");
}

static void testStartedMidPrint() {
    BambuPrintMonitor m(&onEvent, &seen);
    CHECK(is(sendFile(m, "status_running_black_layer13.json"), NOTHING), "a print already running when the monitor starts: no events");
    CHECK(m.runningWithoutJob() && !m.jobActive() && !m.jobPending() && !m.hasJob() && m.jobLayer() == 0,
          "it is flagged as running without job info");
    CHECK(is(sendFile(m, "status_running_white_layer14.json"), {"Source(0,2)"}), "the source still changes; no layer event");
    CHECK(is(sendFile(m, "status_running_layer100.json"), {"Source(33,3)"}) && m.runningWithoutJob(), "nor at layer 100");
    CHECK(is(send(m, state("PAUSE")), NOTHING) && m.runningWithoutJob(), "PAUSE is still a print without job info");
    CHECK(is(sendFile(m, "status_finish_after_print.json"), {"Source(none:65535)"}) && !m.runningWithoutJob(),
          "its FINISH raises no job event and clears the flag");
    CHECK(is(send(m, state("IDLE")), NOTHING) && is(send(m, state("FAILED")), NOTHING) && !m.runningWithoutJob(),
          "IDLE and FAILED with no job raise nothing");

    BambuPrintMonitor preparing(&onEvent, &seen);
    CHECK(is(sendFile(preparing, "status_prepare.json"), NOTHING) && preparing.runningWithoutJob(),
          "PREPARE without a job is flagged too");
    CHECK(is(send(preparing, state("FAILED")), NOTHING) && !preparing.runningWithoutJob(), "and its end raises nothing");

    BambuPrintMonitor late(&onEvent, &seen);
    send(late, stateLayer("RUNNING", 40));
    CHECK(late.runningWithoutJob() && is(send(late, project()), {"Started"}) && !late.runningWithoutJob() && late.jobPending(),
          "a project_file clears the flag");
    CHECK(is(send(late, layer(41)), NOTHING) && late.jobPending() && late.jobLayer() == 0,
          "a layer change before the printer is seen busy again is not the new job's");
    CHECK(is(send(late, stateLayer("RUNNING", 41)), NOTHING) && late.jobActive() && is(send(late, layer(42)), {"Layer(42)"}),
          "the job follows the printer from the next layer change on");
}

static void testJobStart() {
    BambuPrintMonitor m(&onEvent, &seen);
    CHECK(is(send(m, project("ftp://x", "FAIL")), NOTHING) && !m.hasJob() && !m.jobPending() && lastAccepted,
          "a project_file that did not succeed starts nothing");
    CHECK(is(send(m, project("ftp://x", "")), NOTHING) && is(send(m, project("ftp://x", "SUCCES")), NOTHING) &&
          is(send(m, project("ftp://x", "SUCCESSFUL")), NOTHING) && is(send(m, project("ftp://x", "XUCCESS")), NOTHING) &&
          is(send(m, project("ftp://x", "SUCCESs!")), NOTHING) && is(send(m, project("ftp://x", "sUCCESR")), NOTHING),
          "nor one whose result only looks like SUCCESS");
    CHECK(is(send(m, msg("\"command\":\"project_file\",\"url\":\"ftp://x\"")), NOTHING), "nor one without a result");
    CHECK(is(send(m, msg("\"command\":\"push_status\",\"result\":\"SUCCESS\",\"url\":\"ftp://x\"")), NOTHING) &&
          is(send(m, msg("\"result\":\"SUCCESS\",\"url\":\"ftp://x\"")), NOTHING) &&
          is(send(m, readFixture("ams_filament_setting.json")), NOTHING),
          "nor another command that succeeded");
    CHECK(is(send(m, project("ftp://lower", "success")), {"Started"}) && strcmp(m.job().project.url, "ftp://lower") == 0,
          "result is accepted in lower case");
    CHECK(is(send(m, project("ftp://mixed", "SuCcEsS")), {"Stopped(0)", "Started"}) && strcmp(m.job().project.url, "ftp://mixed") == 0,
          "a job that never ran is closed when another starts");

    const std::string longUrl = msg("\"command\":\"project_file\",\"result\":\"SUCCESS\",\"url\":\"" + std::string(900, 'u') + "\"");
    CHECK(is(send(m, longUrl), NOTHING) && !lastAccepted && strcmp(m.job().project.url, "ftp://mixed") == 0,
          "a project_file whose url did not fit is ignored whole");
    CHECK(is(send(m, "{\"print\":{\"gcode_state\":\"RUNNING\",\"layer_num\":5}"), NOTHING) && !lastAccepted &&
          m.state() == BambuGcodeState::Unknown && m.jobPending(),
          "a message that did not scan is ignored whole");

    send(m, stateLayer("RUNNING", 1));
    send(m, layer(2));
    send(m, layer(60));
    CHECK(is(send(m, project("ftp://third")), {"Stopped(60)", "Started"}) && m.jobPending() && m.jobLayer() == 0,
          "a job still running when another starts is stopped at its last layer first");
    CHECK(is(send(m, stateLayer("RUNNING", 60)), NOTHING) && m.jobActive(), "the old layer 60 is not the new job's");
    CHECK(is(send(m, layer(1)), {"Layer(1)"}) && is(send(m, layer(60)), {"Layer(60)"}), "its own layers are");

    BambuPrintMonitor fresh(&onEvent, &seen);
    send(fresh, project());
    CHECK(is(send(fresh, stateLayer("RUNNING", 5)), {"Layer(5)"}),
          "with no layer ever shown before, the first one is believed");

    BambuPrintMonitor nameless(&onEvent, &seen);
    send(nameless, state("FINISH"));
    send(nameless, msg("\"subtask_name\":\"Old\""));
    CHECK(is(send(nameless, msg("\"command\":\"project_file\",\"result\":\"SUCCESS\"")), {"Started"}) &&
          nameless.job().subtaskName[0] == '\0' && !nameless.job().project.hasUrl && nameless.job().project.filamentCount == 0,
          "a bare project_file still starts a job, with nothing borrowed from earlier messages");
}

static void testDuplicatesAndPartials() {
    BambuPrintMonitor m(&onEvent, &seen);
    sendFile(m, "status_finished_idle.json");
    CHECK(is(sendFile(m, "project_file.json"), {"Started"}), "a job starts");
    CHECK(is(sendFile(m, "status_prepare.json"), {"Tray(0,2)"}) && is(sendFile(m, "status_prepare.json"), NOTHING), "PREPARE twice: once");
    CHECK(is(sendFile(m, "status_running_black_layer13.json"), {"Source(33,3)", "Layer(13)"}) &&
          is(sendFile(m, "status_running_black_layer13.json"), NOTHING) &&
          is(sendFile(m, "status_running_black_layer13.json"), NOTHING),
          "layer 13 three times: once");

    CHECK(is(send(m, layer(14)), {"Layer(14)"}) && m.state() == BambuGcodeState::Running, "layer_num alone: the state is kept");
    CHECK(is(send(m, layer(14)), NOTHING) && is(send(m, msg("\"mc_percent\":15")), NOTHING) && m.percent() == 15 &&
          m.totalLayers() == 215 && m.jobLayer() == 14,
          "a message without layer_num keeps the layer");
    CHECK(is(send(m, msg("\"total_layer_num\":300")), NOTHING) && m.totalLayers() == 300 && m.percent() == 15,
          "each progress field is kept on its own");
    CHECK(is(send(m, state("RUNNING")), NOTHING) && is(send(m, msg("\"command\":\"push_status\"")), NOTHING) &&
          is(send(m, "{}"), NOTHING) && m.jobActive(),
          "the state alone, a bare command and an empty message change nothing");
    CHECK(is(send(m, state("SLICING")), NOTHING) && m.state() == BambuGcodeState::Running && m.jobActive() &&
          is(send(m, layer(15)), {"Layer(15)"}),
          "a state this firmware has no name for is passed over");
    CHECK(is(send(m, layer(0)), NOTHING) && is(send(m, layer(-1)), NOTHING) && m.jobLayer() == 15, "layer 0 and below are not layers");
    CHECK(is(send(m, layer(15)), NOTHING) && is(send(m, layer(16)), {"Layer(16)"}), "the same layer after a gap is still a duplicate");
    CHECK(is(send(m, layer(12)), {"Layer(12)"}), "a layer number going back is reported as it is");

    CHECK(is(send(m, source(8451)), NOTHING) && is(send(m, source(2)), {"Source(0,2)"}) && is(send(m, source(2)), NOTHING),
          "the source alone: an event only when it changes");
    CHECK(lastEvent.sourceId == 2 && is(send(m, layer(17)), {"Layer(17)"}) && m.activeSource().ams == 0 && m.activeSource().slot == 2,
          "a message without a source keeps the source");
    CHECK(is(send(m, source(0x8000)), {"Source(none:32768)"}) && lastEvent.sourceId == 0x8000 && !m.activeSource().valid &&
          is(send(m, source(65535)), {"Source(none:65535)"}),
          "a unit BambuTray does not know is reported by its number, and differs from nothing loaded");

    CHECK(is(send(m, state("FINISH")), {"Finished"}) && is(send(m, state("FINISH")), NOTHING), "FINISH twice: one JobFinished");
}

static void testTrays() {
    BambuPrintMonitor m(&onEvent, &seen);
    sendFile(m, "status_finished_idle.json");

    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"PLA\",\"tray_color\":\"112233FF\"")), {"Tray(0,1)"}),
          "a partial message with one slot: its colour changed");
    CHECK(lastEvent.slot.ams == 0 && lastEvent.slot.slot == 1 && lastEvent.tray->color == 0x112233FF && m.trayCount() == 11 &&
          m.findTray(0, 0)->color == 0x56B7E6FF && m.findTray(33, 1)->loaded,
          "the slots it did not list are untouched");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"PLA\",\"tray_color\":\"112233FF\"")), NOTHING), "the same again: nothing");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"PLA\"")), NOTHING) && m.findTray(0, 1)->color == 0x112233FF &&
          m.findTray(0, 1)->hasColor,
          "a slot listed without a colour keeps its colour");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"PETG\"")), {"Tray(0,1)"}) && strcmp(m.findTray(0, 1)->type, "PETG") == 0,
          "the type changed");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"PETG\",\"state\":3,\"remain\":50,\"tray_info_idx\":\"GFG00\"")), NOTHING),
          "state, remain and tray_info_idx are not changes");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"state\":160")), {"Tray(0,1)"}) && !m.findTray(0, 1)->loaded &&
          m.findTray(0, 1)->type[0] == '\0' && !lastEvent.tray->loaded,
          "listed without a tray_type: the spool was taken out");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"tray_color\":\"00000000\"")), NOTHING) &&
          is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"\",\"tray_color\":\"FFFFFFFF\"")), NOTHING),
          "the colour of an empty slot is not a change");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"PETG\",\"tray_color\":\"FFFFFFFF\"")), {"Tray(0,1)"}) &&
          m.findTray(0, 1)->loaded,
          "a spool was put in");
    CHECK(is(send(m, tray(0, "\"id\":\"3\",\"tray_type\":\"TPU\"")), {"Tray(0,3)"}) && m.findTray(0, 3)->loaded && !m.findTray(0, 3)->hasColor,
          "the slot that was empty from the start gets a spool");
    CHECK(is(send(m, tray(0, "\"id\":\"3\",\"tray_type\":\"TPU\",\"tray_color\":\"00FF00FF\"")), {"Tray(0,3)"}) &&
          m.findTray(0, 3)->hasColor && m.findTray(0, 3)->color == 0x00FF00FF,
          "a colour becoming known is a change");
    CHECK(is(send(m, tray(33, "\"id\":\"1\",\"tray_type\":\"PLA\",\"tray_color\":\"FFF144FF\"")), NOTHING) &&
          is(send(m, tray(33, "\"id\":\"1\",\"tray_type\":\"PLA\",\"tray_color\":\"FFF144FE\"")), {"Tray(33,1)"}),
          "the unit is part of a tray's name");

    CHECK(is(send(m, tray(1, "\"id\":\"0\",\"tray_type\":\"ABS\",\"tray_color\":\"000000FF\"")), NOTHING) && m.trayCount() == 12 &&
          m.findTray(1, 0) && m.findTray(1, 0)->loaded && m.tray(11) == m.findTray(1, 0) && !m.tray(12),
          "a tray seen for the first time is recorded without an event");
    CHECK(is(send(m, tray(1, "\"id\":\"0\",\"tray_type\":\"ABS\",\"tray_color\":\"000000FE\"")), {"Tray(1,0)"}), "and raises events from then on");
    CHECK(is(send(m, msg("\"ams\":{\"ams\":[{\"id\":\"0\",\"tray\":[{\"id\":\"0\",\"tray_type\":\"ASA\"},{\"id\":\"2\"}]},"
                         "{\"id\":\"33\",\"tray\":[{\"id\":\"0\",\"tray_type\":\"PC\"}]}]}")),
             {"Tray(0,0)", "Tray(0,2)", "Tray(33,0)"}),
          "several trays changing in one message, in the order they are listed");

    BambuPrintMonitor full(&onEvent, &seen);
    for (int unit = 0; unit < 60; unit++) {
        send(full, tray(unit, "\"id\":\"0\",\"tray_type\":\"PLA\""));
        if (unit + 1 == static_cast<int>(BambuPrintMonitor::MAX_TRAYS)) {
            CHECK(full.trayCount() == BambuPrintMonitor::MAX_TRAYS && !full.traysDropped(), "the tray table can be filled to the last place");
        }
    }
    CHECK(full.trayCount() == BambuPrintMonitor::MAX_TRAYS && full.traysDropped() && !full.findTray(59, 0) && full.findTray(53, 0),
          "trays past the table are dropped and flagged");
    CHECK(is(send(full, tray(59, "\"id\":\"0\",\"tray_type\":\"ABS\"")), NOTHING) &&
          is(send(full, tray(53, "\"id\":\"0\",\"tray_type\":\"ABS\"")), {"Tray(53,0)"}),
          "the trays in the table still work when it is full");
}

static void testResetAndNoCallback() {
    BambuPrintMonitor m(&onEvent, &seen);
    sendFile(m, "status_finished_idle.json");
    sendFile(m, "project_file.json");
    sendFile(m, "status_prepare.json");
    sendFile(m, "status_running_black_layer13.json");
    for (int unit = 100; unit < 160; unit++) send(m, tray(unit, "\"id\":\"0\""));
    CHECK(m.jobActive() && m.traysDropped() && m.sourceKnown() && m.jobLayer() == 13, "a monitor in the middle of a print");
    m.reset();
    CHECK(!m.hasJob() && !m.jobPending() && !m.jobActive() && !m.runningWithoutJob() && m.trayCount() == 0 && !m.traysDropped() &&
          !m.sourceKnown() && m.state() == BambuGcodeState::Unknown && m.jobLayer() == 0 && m.totalLayers() == 0 &&
          m.percent() == 0 && m.job().project.url[0] == '\0' && m.job().subtaskName[0] == '\0' && !m.findTray(0, 0),
          "reset() forgets everything");
    CHECK(is(send(m, tray(7, "\"id\":\"5\"")), NOTHING) && m.trayCount() == 1 && m.tray(0) == m.findTray(7, 5) &&
          !m.tray(0)->loaded && !m.tray(0)->hasColor && m.tray(0)->color == 0 && m.tray(0)->type[0] == '\0',
          "the first tray after reset() shows nothing of the tray that had its place");
    m.reset();
    CHECK(is(sendFile(m, "status_running_white_layer14.json"), NOTHING) && m.runningWithoutJob() && m.trayCount() == 11,
          "after reset() the first status only records again");
    send(m, project());
    CHECK(is(send(m, stateLayer("RUNNING", 14)), NOTHING) && is(send(m, layer(15)), {"Layer(15)"}),
          "and a layer shown before a job is not believed until it moves");
    m.reset();
    send(m, project());
    CHECK(is(send(m, stateLayer("RUNNING", 15)), {"Layer(15)"}), "reset() also forgets the layer that was showing");

    BambuPrintMonitor silent(nullptr, nullptr);
    static BambuReport report;
    static BambuReportParser parser;
    bool accepted = true;
    for (const char* file : {"status_finished_idle.json", "project_file.json", "status_prepare.json",
                             "status_running_black_layer13.json", "status_running_white_layer14.json"}) {
        const std::string json = readFixture(file);
        parser.begin(&report);
        parser.feed(json.data(), json.size());
        parser.finish();
        accepted = silent.update(report) && accepted;
    }
    CHECK(accepted && silent.jobActive() && silent.jobLayer() == 14 && silent.activeSource().slot == 2,
          "without a callback the monitor still keeps track");
}

int main() {
    printf("=== Bambu print monitor tests ===\n");
    testRealPrint();
    testSecondPrint();
    testStoppedPrint();
    testStartedMidPrint();
    testJobStart();
    testDuplicatesAndPartials();
    testTrays();
    testResetAndNoCallback();
    CHECK(eventFaults == 0, "every event carried the fields of its kind and no others");
    printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
