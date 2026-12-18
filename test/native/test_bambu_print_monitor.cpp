// Bambu print monitor tests — #387. Reports are made the way the firmware
// makes them: JSON through BambuReportParser. The fixtures are messages from a
// P3C; the short messages are hand-written partial updates. The spool_*
// fixtures are from one test on the printer: the spool in unit 0 slot 1 was
// pulled out and put back 13 seconds later.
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
static Events jobsSeen;  // per job event: what event.job showed while the callback ran
static BambuPrintEvent lastEvent;
static BambuPrintMonitor* watched = nullptr;
static int eventFaults = 0;

static void onEvent(void* context, const BambuPrintEvent& e) {
    Events& out = *static_cast<Events*>(context);
    lastEvent = e;
    const bool trayEvent = e.type == BambuPrintEventType::TrayChanged || e.type == BambuPrintEventType::SpoolInserted ||
                           e.type == BambuPrintEventType::SpoolRemoved;
    const bool jobEvent = !trayEvent && e.type != BambuPrintEventType::ActiveSourceChanged;
    if (watched && (e.job != nullptr) != jobEvent) eventFaults++;
    if (watched && e.job && e.job != &watched->job()) eventFaults++;
    if ((e.tray != nullptr) != trayEvent) eventFaults++;
    if (trayEvent && (!e.slot.valid || !e.tray || !BambuTray::same(e.tray->slot, e.slot))) eventFaults++;
    if (watched && trayEvent && e.tray != watched->findTray(e.slot.ams, e.slot.slot)) eventFaults++;
    const std::string where = "(" + std::to_string(e.slot.ams) + "," + std::to_string(e.slot.slot) + ")";
    if (e.job && e.type != BambuPrintEventType::LayerChanged) {
        jobsSeen.push_back(std::string(e.job->project.url) + " " + e.job->subtaskName + " " + e.job->project.param);
    }
    switch (e.type) {
        case BambuPrintEventType::JobStarted:  out.push_back("Started"); break;
        case BambuPrintEventType::JobFinished: out.push_back("Finished"); break;
        case BambuPrintEventType::JobStopped:  out.push_back("Stopped(" + std::to_string(e.layer) + ")"); break;
        case BambuPrintEventType::LayerChanged: out.push_back("Layer(" + std::to_string(e.layer) + ")"); break;
        case BambuPrintEventType::TrayChanged: out.push_back("Tray" + where); break;
        case BambuPrintEventType::SpoolInserted:
            out.push_back("In" + where);
            if (e.tray && !e.tray->present) eventFaults++;
            break;
        case BambuPrintEventType::SpoolRemoved:
            out.push_back("Out" + where);
            if (e.tray && e.tray->present) eventFaults++;
            break;
        case BambuPrintEventType::ActiveSourceChanged:
            out.push_back(e.slot.valid ? "Source" + where : "Source(none:" + std::to_string(e.sourceId) + ")");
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
    jobsSeen.clear();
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
static std::string bits(const char* hex) { return msg(std::string("\"ams\":{\"tray_exist_bits\":\"") + hex + "\"}"); }
static std::string trayWithBits(int unit, const std::string& slotFields, const char* hex) {
    return msg("\"ams\":{\"ams\":[{\"id\":\"" + std::to_string(unit) + "\",\"tray\":[{" + slotFields + "}]}],\"tray_exist_bits\":\"" +
               hex + "\"}");
}
// present, presentByBit, loaded and type of one tray, as text.
static std::string shows(const BambuPrintMonitor& m, uint8_t unit, uint8_t slot) {
    const BambuTrayState* t = m.findTray(unit, slot);
    if (!t) return "unknown";
    return std::string(t->present ? "present" : "absent") + (t->presentByBit ? "/bit" : "/type") +
           (t->loaded ? std::string("/") + t->type : std::string("/undescribed"));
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
    CHECK(shows(m, 33, 0) == "present/bit/undescribed" && shows(m, 0, 3) == "absent/bit/undescribed" &&
          shows(m, 0, 2) == "present/bit/PLA" && shows(m, 33, 6) == "present/bit/ABS",
          "unit 33 slot 0 has a spool that is not described; unit 0 slot 3 has none");
    size_t presentCount = 0;
    for (size_t i = 0; i < m.trayCount(); i++) presentCount += m.tray(i)->present && m.tray(i)->presentByBit ? 1 : 0;
    CHECK(presentCount == 10 && m.findTray(0, 0)->flatIndex == 0 && m.findTray(0, 3)->flatIndex == 3 &&
          m.findTray(33, 0)->flatIndex == 37 && m.findTray(33, 6)->flatIndex == 43,
          "ten of the eleven slots have a spool, each by its own bit");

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
          is(play(send(m, flicker)), NOTHING) && lastAccepted,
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
    CHECK(shows(m, 33, 0) == "present/bit/undescribed" && shows(m, 0, 3) == "absent/bit/undescribed" &&
          shows(m, 0, 2) == "present/bit/PETG",
          "no spool moved during the print");
}

static void testSpoolOutAndBack() {
    BambuPrintMonitor m(&onEvent, &seen);
    CHECK(is(sendFile(m, "spool_back_settled.json"), NOTHING) && shows(m, 0, 1) == "present/bit/PLA" && m.trayCount() == 11,
          "before the test: unit 0 slot 1 holds PLA");
    CHECK(is(sendFile(m, "spool_out_unit0_slot1.json"), {"Out(0,1)", "Tray(0,1)"}), "the spool is pulled out: removed, and no longer described");
    CHECK(shows(m, 0, 1) == "absent/bit/undescribed" && lastEvent.tray == m.findTray(0, 1) && !lastEvent.tray->present &&
          m.findTray(0, 1)->type[0] == '\0',
          "the slot is empty");
    CHECK(shows(m, 0, 0) == "present/bit/PLA" && shows(m, 0, 2) == "present/bit/PETG" && shows(m, 0, 3) == "absent/bit/undescribed" &&
          shows(m, 33, 0) == "present/bit/undescribed" && shows(m, 33, 1) == "present/bit/PLA",
          "the other slots are as they were");
    CHECK(is(sendFile(m, "spool_out_unit0_slot1.json"), NOTHING), "the same report again raises nothing");
    CHECK(is(sendFile(m, "spool_back_present_no_type.json"), {"In(0,1)"}), "the spool goes back in: inserted at once, before it has a type");
    CHECK(shows(m, 0, 1) == "present/bit/undescribed" && lastEvent.type == BambuPrintEventType::SpoolInserted &&
          lastEvent.slot.ams == 0 && lastEvent.slot.slot == 1 && lastEvent.tray->present && !lastEvent.tray->loaded,
          "the slot has a spool that is not described yet");
    CHECK(is(sendFile(m, "spool_back_reading.json"), NOTHING) && shows(m, 0, 1) == "present/bit/undescribed",
          "while the AMS reads the spool nothing changes");
    CHECK(is(sendFile(m, "spool_back_settled.json"), {"Tray(0,1)"}), "the AMS has read it: the slot is described again");
    CHECK(shows(m, 0, 1) == "present/bit/PLA" && lastEvent.tray->color == 0x61C680FF && lastEvent.tray->loaded && lastEvent.tray->present,
          "PLA in its colour, as before");
    CHECK(is(sendFile(m, "spool_back_settled.json"), NOTHING) && m.trayCount() == 11, "and nothing more");

    BambuPrintMonitor late(&onEvent, &seen);
    CHECK(is(sendFile(late, "spool_out_unit0_slot1.json"), NOTHING) && shows(late, 0, 1) == "absent/bit/undescribed",
          "a monitor that starts while the spool is out only records the empty slot");
    Events all;
    for (const char* file : {"spool_back_present_no_type.json", "spool_back_reading.json", "spool_back_settled.json"}) {
        const Events e = sendFile(late, file);
        all.insert(all.end(), e.begin(), e.end());
    }
    CHECK(is(all, {"In(0,1)", "Tray(0,1)"}) && shows(late, 0, 1) == "present/bit/PLA", "and then sees it come back: inserted, later described");
}

static void testPresenceByBits() {
    BambuPrintMonitor m(&onEvent, &seen);
    sendFile(m, "spool_back_settled.json");
    CHECK(is(send(m, bits("fe000000005")), {"Out(0,1)", "Tray(0,1)"}) && shows(m, 0, 1) == "absent/bit/undescribed" &&
          !m.findTray(0, 1)->hasColor && m.findTray(0, 1)->color == 0 && lastEvent.type == BambuPrintEventType::TrayChanged,
          "the bits alone, with no tray listed: the spool is out and takes its description with it");
    CHECK(is(send(m, bits("fe000000005")), NOTHING) && is(send(m, bits("FE000000007")), {"In(0,1)"}) &&
          shows(m, 0, 1) == "present/bit/undescribed" && !lastEvent.tray->loaded && !lastEvent.tray->hasColor,
          "and back in: present, not described until the AMS has read it");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"PLA\"")), {"Tray(0,1)"}) && shows(m, 0, 1) == "present/bit/PLA",
          "the AMS reads it");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"state\":0")), NOTHING) && is(send(m, tray(0, "\"id\":\"1\"")), NOTHING) &&
          shows(m, 0, 1) == "present/bit/PLA",
          "a tray that goes by its bit is not emptied by a bare slot in a report without the bits");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"\"")), {"Tray(0,1)"}) && shows(m, 0, 1) == "present/bit/undescribed",
          "an empty tray_type takes the description away, and leaves presence alone");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"PETG\"")), {"Tray(0,1)"}) && shows(m, 0, 1) == "present/bit/PETG",
          "nor does a type coming back without the bits insert a spool");
    CHECK(is(send(m, trayWithBits(0, "\"id\":\"1\",\"tray_type\":\"PETG\"", "xyz")), NOTHING) &&
          is(send(m, trayWithBits(0, "\"id\":\"1\",\"tray_type\":\"PETG\"", "")), NOTHING) &&
          is(send(m, msg("\"ams\":{\"tray_exist_bits\":0}")), NOTHING) && shows(m, 0, 1) == "present/bit/PETG" &&
          shows(m, 33, 6) == "present/bit/ABS",
          "bits that cannot be read are no bits: presence stays");
    CHECK(is(send(m, bits("0")), {"Out(0,0)", "Tray(0,0)", "Out(0,1)", "Tray(0,1)", "Out(0,2)", "Tray(0,2)", "Out(33,0)", "Out(33,1)",
                                  "Tray(33,1)", "Out(33,2)", "Tray(33,2)", "Out(33,3)", "Tray(33,3)", "Out(33,4)", "Tray(33,4)",
                                  "Out(33,5)", "Tray(33,5)", "Out(33,6)", "Tray(33,6)"}) &&
          shows(m, 33, 6) == "absent/bit/undescribed",
          "all bits clear: every spool is out, in the order the trays are known; the described ones lose their description");
    CHECK(is(send(m, bits("80000000008")), {"In(0,3)", "In(33,6)"}) && shows(m, 0, 3) == "present/bit/undescribed",
          "bit 3 is unit 0 slot 3 and bit 43 is unit 33 slot 6");
    CHECK(is(send(m, bits("FFFFF01FFFFF0000")), {"Out(0,3)", "Out(33,6)"}), "bits of slots that are not known raise nothing");
    CHECK(is(send(m, trayWithBits(0, "\"id\":\"1\",\"tray_type\":\"ASA\"", "2000000002")), {"In(0,1)", "Tray(0,1)", "In(33,0)"}) &&
          shows(m, 0, 1) == "present/bit/ASA" && lastEvent.slot.ams == 33,
          "a listed tray gets its events together, presence first; the bits of unlisted trays follow");
    CHECK(is(send(m, trayWithBits(0, "\"id\":\"1\"", "2000000000")), {"Out(0,1)", "Tray(0,1)"}) && shows(m, 0, 1) == "absent/bit/undescribed",
          "removed and undescribed in one report");
    CHECK(is(send(m, trayWithBits(0, "\"id\":\"1\",\"tray_type\":\"PLA\"", "2000000002")), {"In(0,1)", "Tray(0,1)"}) &&
          lastEvent.tray->present && lastEvent.tray->loaded,
          "inserted and described in one report: both events carry the tray as it is afterwards");

    BambuPrintMonitor units(&onEvent, &seen);
    for (const char* t : {"1,\"id\":\"0\"", "3,\"id\":\"3\"", "2,\"id\":\"1\""}) {
        send(units, tray(t[0] - '0', std::string(t + 2) + ",\"tray_type\":\"PLA\""));
    }
    CHECK(units.findTray(1, 0)->flatIndex == 4 && units.findTray(3, 3)->flatIndex == 15 && units.findTray(2, 1)->flatIndex == 9,
          "units 1 to 3 follow unit 0, four bits each");
    CHECK(is(send(units, bits("8210")), NOTHING) && is(send(units, bits("8010")), {"Out(2,1)", "Tray(2,1)"}) &&
          is(send(units, bits("0210")), {"Out(3,3)", "Tray(3,3)", "In(2,1)"}) && is(send(units, bits("200")), {"Out(1,0)", "Tray(1,0)"}),
          "bit 4 is unit 1 slot 0, bit 9 unit 2 slot 1, bit 15 unit 3 slot 3");
}

static void testBitOnlyRemoval() {
    BambuPrintMonitor m(&onEvent, &seen);
    send(m, trayWithBits(0, "\"id\":\"1\",\"tray_type\":\"PLA\",\"tray_color\":\"112233FF\"", "2"));
    CHECK(shows(m, 0, 1) == "present/bit/PLA" && m.findTray(0, 1)->hasColor, "PLA in unit 0 slot 1, by its bit");
    CHECK(is(send(m, tray(0, "\"id\":\"2\",\"tray_type\":\"PETG\"")), NOTHING) && shows(m, 0, 1) == "present/bit/PLA",
          "a report without bits leaves the description alone");
    CHECK(is(send(m, trayWithBits(0, "\"id\":\"1\",\"tray_type\":\"ABS\"", "0")), {"Out(0,1)", "Tray(0,1)"}) &&
          shows(m, 0, 1) == "absent/bit/ABS",
          "a type in the same report as the clear bit wins");
    send(m, trayWithBits(0, "\"id\":\"1\",\"tray_type\":\"PLA\",\"tray_color\":\"112233FF\"", "2"));
    CHECK(is(send(m, bits("0")), {"Out(0,1)", "Tray(0,1)"}) && shows(m, 0, 1) == "absent/bit/undescribed" &&
          lastEvent.type == BambuPrintEventType::TrayChanged && !lastEvent.tray->loaded && !lastEvent.tray->hasColor,
          "a clear bit alone: removed, then undescribed");
    CHECK(is(send(m, bits("2")), {"In(0,1)"}) && shows(m, 0, 1) == "present/bit/undescribed" && !lastEvent.tray->hasColor &&
          lastEvent.tray->type[0] == '\0',
          "the next spool goes in undescribed, with nothing of the one before");
}

static void testPresenceWithoutBits() {
    BambuPrintMonitor m(&onEvent, &seen);
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"PLA\",\"tray_color\":\"112233FF\"")), NOTHING) &&
          shows(m, 0, 1) == "present/type/PLA",
          "a printer that sends no bits: a described slot counts as holding a spool");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"PLA\",\"tray_color\":\"445566FF\"")), {"Tray(0,1)"}) &&
          is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"PETG\"")), {"Tray(0,1)"}) && shows(m, 0, 1) == "present/type/PETG",
          "a new colour or type is a change of description, not of spool");
    CHECK(is(send(m, tray(0, "\"id\":\"1\"")), {"Out(0,1)", "Tray(0,1)"}) && shows(m, 0, 1) == "absent/type/undescribed",
          "the type going away is the spool going away");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"state\":3")), NOTHING) && is(send(m, "{}"), NOTHING) &&
          is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"ABS\"")), {"In(0,1)", "Tray(0,1)"}) && shows(m, 0, 1) == "present/type/ABS",
          "and the type coming back is the spool coming back");
    CHECK(is(send(m, tray(0, "\"id\":\"2\"")), NOTHING) && shows(m, 0, 2) == "absent/type/undescribed",
          "an undescribed slot seen for the first time counts as empty");
    send(m, tray(0, "\"id\":\"5\",\"tray_type\":\"PLA\",\"tray_color\":\"112233FF\""));
    CHECK(is(send(m, tray(0, "\"id\":\"5\",\"tray_type\":\"\"")), {"Out(0,5)", "Tray(0,5)"}) &&
          is(send(m, tray(0, "\"id\":\"5\",\"tray_type\":\"PETG\"")), {"In(0,5)", "Tray(0,5)"}) &&
          !lastEvent.tray->hasColor && lastEvent.tray->color == 0,
          "a spool taken out leaves no colour for the one put in after it");

    CHECK(is(send(m, bits("4")), NOTHING) && shows(m, 0, 2) == "present/bit/undescribed" && shows(m, 0, 1) == "absent/bit/ABS",
          "the first bits a tray gets only correct it: no event, in either direction");
    CHECK(is(send(m, bits("6")), {"In(0,1)"}) && is(send(m, bits("2")), {"Out(0,2)"}), "from then on the bits raise events");
    CHECK(is(send(m, tray(0, "\"id\":\"2\",\"tray_type\":\"TPU\"")), {"Tray(0,2)"}) && shows(m, 0, 2) == "absent/bit/TPU" &&
          is(send(m, tray(0, "\"id\":\"2\"")), NOTHING) && shows(m, 0, 2) == "absent/bit/TPU" &&
          is(send(m, tray(0, "\"id\":\"2\",\"tray_type\":\"\"")), {"Tray(0,2)"}) && shows(m, 0, 2) == "absent/bit/undescribed",
          "and neither the type nor a bare slot stands in for them any more");

    BambuPrintMonitor odd(&onEvent, &seen);
    CHECK(is(send(odd, trayWithBits(128, "\"id\":\"0\",\"tray_type\":\"PLA\"", "ffffffffffffffff")), NOTHING) &&
          shows(odd, 128, 0) == "present/type/PLA" && odd.findTray(128, 0)->flatIndex == -1,
          "a unit BambuTray does not know has no bit: its presence follows the type");
    CHECK(is(send(odd, trayWithBits(128, "\"id\":\"0\"", "ffffffffffffffff")), {"Out(128,0)", "Tray(128,0)"}) &&
          is(send(odd, bits("0")), NOTHING) && shows(odd, 128, 0) == "absent/type/undescribed" &&
          is(send(odd, trayWithBits(128, "\"id\":\"0\",\"tray_type\":\"PLA\"", "0")), {"In(128,0)", "Tray(128,0)"}),
          "also in reports that carry bits");
    CHECK(is(send(odd, trayWithBits(4, "\"id\":\"0\",\"tray_type\":\"PLA\"", "0")), NOTHING) && odd.findTray(4, 0)->flatIndex == -1 &&
          shows(odd, 4, 0) == "present/type/PLA" &&
          is(send(odd, trayWithBits(0, "\"id\":\"4\",\"tray_type\":\"PLA\"", "0")), NOTHING) && odd.findTray(0, 4)->flatIndex == -1 &&
          shows(odd, 0, 4) == "present/type/PLA" &&
          is(send(odd, trayWithBits(33, "\"id\":\"7\",\"tray_type\":\"PLA\"", "0")), NOTHING) && odd.findTray(33, 7)->flatIndex == -1,
          "the same for a unit 4 and for a slot the unit does not have");
    CHECK(is(send(odd, trayWithBits(254, "\"id\":\"0\",\"tray_type\":\"PLA\"", "0")), NOTHING) && odd.findTray(254, 0)->flatIndex == -1 &&
          is(send(odd, trayWithBits(255, "\"id\":\"0\",\"tray_type\":\"PLA\"", "0")), NOTHING) && odd.findTray(255, 0)->flatIndex == -1 &&
          shows(odd, 254, 0) == "present/type/PLA" && shows(odd, 255, 0) == "present/type/PLA",
          "and for the external spools, which have a flat index but no bit");
    CHECK(is(send(odd, trayWithBits(0, "\"id\":\"3\",\"tray_type\":\"PLA\"", "0")), NOTHING) && shows(odd, 0, 3) == "absent/bit/PLA" &&
          is(send(odd, trayWithBits(1, "\"id\":\"0\"", "10")), NOTHING) && shows(odd, 1, 0) == "present/bit/undescribed",
          "a tray first seen together with the bits takes its presence from them, without an event");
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
          is(send(m, readFixture("ams_filament_setting.json")), NOTHING) && lastAccepted,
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
    const std::string deep = std::string(BambuJsonScan::MAX_DEPTH, '[') + "[@]" + std::string(BambuJsonScan::MAX_DEPTH, ']');
    CHECK(is(send(m, msg("\"zz\":" + deep + ",\"gcode_state\":\"RUNNING\",\"layer_num\":5")), NOTHING) && !lastAccepted &&
          m.state() == BambuGcodeState::Unknown,
          "so is a message with a part too deep to check");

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
    CHECK(is(send(m, layer(12)), NOTHING) && m.jobLayer() == 16 && is(send(m, layer(14)), NOTHING) && m.jobLayer() == 16,
          "a layer number going back is not news: the job stays at its layer");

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
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"\",\"state\":160")), {"Tray(0,1)"}) && !m.findTray(0, 1)->loaded &&
          m.findTray(0, 1)->type[0] == '\0' && !lastEvent.tray->loaded,
          "an empty tray_type: the slot is no longer described");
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
    CHECK(is(send(m, tray(0, "\"id\":\"3\",\"tray_type\":\"\"")), {"Tray(0,3)"}) && !m.findTray(0, 3)->hasColor &&
          m.findTray(0, 3)->color == 0 &&
          is(send(m, tray(0, "\"id\":\"3\",\"tray_type\":\"PETG\"")), {"Tray(0,3)"}) && !lastEvent.tray->hasColor,
          "an emptied slot loses its colour too: the next spool does not get it");
    CHECK(is(send(m, tray(0, "\"id\":\"3\",\"tray_color\":\"00000000\"")), {"Tray(0,3)"}) && lastEvent.tray->hasColor &&
          lastEvent.tray->color == 0 && is(send(m, tray(0, "\"id\":\"3\",\"tray_color\":\"00000000\"")), NOTHING),
          "a colour of 00000000 becoming known is a change, once");
    CHECK(is(send(m, tray(33, "\"id\":\"1\",\"tray_type\":\"PLA\",\"tray_color\":\"FFF144FF\"")), NOTHING) &&
          is(send(m, tray(33, "\"id\":\"1\",\"tray_type\":\"PLA\",\"tray_color\":\"FFF144FE\"")), {"Tray(33,1)"}),
          "the unit is part of a tray's name");

    CHECK(is(send(m, tray(1, "\"id\":\"0\",\"tray_type\":\"ABS\",\"tray_color\":\"000000FF\"")), NOTHING) && m.trayCount() == 12 &&
          m.findTray(1, 0) && m.findTray(1, 0)->loaded && m.tray(11) == m.findTray(1, 0) && !m.tray(12),
          "a tray seen for the first time is recorded without an event");
    CHECK(is(send(m, tray(1, "\"id\":\"0\",\"tray_type\":\"ABS\",\"tray_color\":\"000000FE\"")), {"Tray(1,0)"}), "and raises events from then on");
    CHECK(is(send(m, msg("\"ams\":{\"ams\":[{\"id\":\"0\",\"tray\":[{\"id\":\"0\",\"tray_type\":\"ASA\"},{\"id\":\"2\",\"tray_type\":\"\"}]},"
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

static void testPartialSlots() {
    // The two messages of the review of 2e33d1c: only the remaining filament changed.
    BambuPrintMonitor review(&onEvent, &seen);
    CHECK(is(send(review, "{\"print\":{\"ams\":{\"ams\":[{\"id\":0,\"tray\":[{\"id\":1,\"tray_type\":\"PLA\",\"remain\":90}]}]}}}"), NOTHING) &&
          is(send(review, "{\"print\":{\"ams\":{\"ams\":[{\"id\":0,\"tray\":[{\"id\":1,\"remain\":89}]}]}}}"), NOTHING) &&
          shows(review, 0, 1) == "present/type/PLA",
          "a slot listed with only its remaining filament keeps its type and raises nothing");

    BambuPrintMonitor m(&onEvent, &seen);
    send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"PLA\",\"tray_color\":\"112233FF\""));
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"state\":3,\"remain\":50")), NOTHING) &&
          is(send(m, tray(0, "\"id\":\"1\",\"tray_info_idx\":\"GFA00\"")), NOTHING) &&
          is(send(m, tray(0, "\"id\":\"1\",\"tray_color\":\"112233FF\"")), NOTHING) && shows(m, 0, 1) == "present/type/PLA" &&
          m.findTray(0, 1)->color == 0x112233FF,
          "no bits: a slot with any field besides id and state is a partial update");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"tray_color\":\"445566FF\"")), {"Tray(0,1)"}) && shows(m, 0, 1) == "present/type/PLA" &&
          lastEvent.tray->color == 0x445566FF,
          "a colour alone changes the colour and keeps the type");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":null,\"remain\":5")), NOTHING) && shows(m, 0, 1) == "present/type/PLA",
          "a tray_type the report rejected counts as missing");
    CHECK(is(send(m, "{\"print\":{\"ams\":{\"ams\":[{\"id\":0,\"tray\":[{\"id\":1,\"remain\":null}]}]}}}"), NOTHING) &&
          lastAccepted && shows(m, 0, 1) == "present/type/PLA" && m.findTray(0, 1)->color == 0x445566FF,
          "no bits: a slot whose only field was rejected is not an empty slot");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":5")), NOTHING) && is(send(m, tray(0, "\"id\":\"1\",\"tray_color\":\"zz\"")), NOTHING) &&
          is(send(m, tray(0, "\"id\":\"1\",\"state\":null")), NOTHING) && is(send(m, tray(0, "\"id\":\"1\",\"state\":3,\"remain\":{}")), NOTHING) &&
          shows(m, 0, 1) == "present/type/PLA",
          "nor is one whose other fields were all rejected");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"state\":160")), {"Out(0,1)", "Tray(0,1)"}) && shows(m, 0, 1) == "absent/type/undescribed" &&
          m.findTray(0, 1)->type[0] == '\0',
          "no bits: a slot with only an id and a state is an empty slot");
    send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"PLA\""));
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"\",\"remain\":5,\"tray_color\":\"445566FF\"")), {"Out(0,1)", "Tray(0,1)"}),
          "an empty tray_type empties the slot whatever else is listed");

    BambuPrintMonitor b(&onEvent, &seen);
    send(b, trayWithBits(0, "\"id\":\"1\",\"tray_type\":\"PLA\",\"tray_color\":\"112233FF\"", "2"));
    CHECK(is(send(b, trayWithBits(0, "\"id\":\"1\",\"remain\":89", "2")), NOTHING) &&
          is(send(b, trayWithBits(0, "\"id\":\"1\",\"state\":5", "2")), NOTHING) && is(send(b, trayWithBits(0, "\"id\":\"1\"", "2")), NOTHING) &&
          shows(b, 0, 1) == "present/bit/PLA",
          "bit set: a slot without a type keeps its description, bare or not");
    CHECK(is(send(b, trayWithBits(0, "\"id\":\"1\",\"remain\":89,\"tray_color\":\"112233FF\"", "0")), {"Out(0,1)", "Tray(0,1)"}) &&
          shows(b, 0, 1) == "absent/bit/undescribed",
          "bit clear: a slot without a type loses its description, bare or not");
    CHECK(is(send(b, trayWithBits(0, "\"id\":\"1\",\"tray_type\":\"PETG\"", "0")), {"Tray(0,1)"}) && shows(b, 0, 1) == "absent/bit/PETG" &&
          is(send(b, trayWithBits(0, "\"id\":\"1\",\"tray_type\":\"PETG\"", "0")), NOTHING),
          "a type that comes with a clear bit is kept as it is said, steadily");
    CHECK(is(send(b, bits("0")), NOTHING) && shows(b, 0, 1) == "absent/bit/PETG" &&
          is(send(b, trayWithBits(0, "\"id\":\"1\"", "zz")), NOTHING) && shows(b, 0, 1) == "absent/bit/PETG",
          "bits alone, or a bare slot with unreadable bits, leave the description standing");

    BambuPrintMonitor odd(&onEvent, &seen);
    send(odd, trayWithBits(128, "\"id\":\"0\",\"tray_type\":\"PLA\"", "0"));
    CHECK(is(send(odd, trayWithBits(128, "\"id\":\"0\",\"remain\":7", "0")), NOTHING) && shows(odd, 128, 0) == "present/type/PLA" &&
          is(send(odd, trayWithBits(128, "\"id\":\"0\"", "ffffffffffffffff")), {"Out(128,0)", "Tray(128,0)"}),
          "a unit without a bit is judged by the shape of the slot, also when the report has bits");
}

// Review of 1d51530: a slot first listed with only its remaining filament
// says nothing about presence. present is false by default there, and must
// not be read as "empty", nor raise an event once the presence is said.
static void testPresenceNotYetKnown() {
    BambuPrintMonitor m(&onEvent, &seen);
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"remain\":50")), NOTHING) && m.findTray(0, 1) &&
              !m.findTray(0, 1)->presenceKnown,
          "a slot listed with only remain: presence not known yet");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"tray_type\":\"PLA\"")), {"Tray(0,1)"}) &&
              m.findTray(0, 1)->presenceKnown && shows(m, 0, 1) == "present/type/PLA",
          "the type that follows makes it known, with no SpoolInserted: that is the first word on it");
    CHECK(is(send(m, tray(0, "\"id\":\"1\",\"state\":160")), {"Out(0,1)", "Tray(0,1)"}),
          "after that a change is news as before");

    BambuPrintMonitor b(&onEvent, &seen);
    CHECK(is(send(b, tray(0, "\"id\":\"1\",\"remain\":50")), NOTHING) && !b.findTray(0, 1)->presenceKnown,
          "no bits yet: not known");
    CHECK(is(send(b, bits("2")), NOTHING) && b.findTray(0, 1)->presenceKnown && shows(b, 0, 1) == "present/bit/undescribed",
          "the first bits make it known without an event");
    BambuPrintMonitor e(&onEvent, &seen);
    CHECK(is(send(e, tray(0, "\"id\":\"1\"")), NOTHING) && e.findTray(0, 1)->presenceKnown && shows(e, 0, 1) == "absent/type/undescribed",
          "a bare slot is known to be empty");
}

static void testRejectedFields() {
    BambuPrintMonitor m(&onEvent, &seen);
    CHECK(is(send(m, "{\"print\":{\"command\":\"project_file\",\"result\":\"SUCCESS\",\"result\":null}}"), NOTHING) && lastAccepted &&
          !m.hasJob() && !m.jobPending(),
          "a result that was rejected starts no job, whatever text came before it");
    CHECK(is(send(m, "{\"print\":{\"command\":\"project_file\",\"command\":7,\"result\":\"SUCCESS\"}}"), NOTHING) && !m.hasJob(),
          "nor does a command that was rejected");
    CHECK(is(send(m, msg("\"command\":\"project_file\",\"result\":\"SUCCESS\",\"url\":\"ftp://a\",\"subtask_name\":\"Old\",\"subtask_name\":5")),
             {"Started"}) && m.job().subtaskName[0] == '\0' && strcmp(m.job().project.url, "ftp://a") == 0,
          "a rejected subtask_name leaves the job without a name");
    send(m, stateLayer("RUNNING", 1));
    CHECK(is(send(m, "{\"print\":{\"gcode_state\":\"FINISH\",\"gcode_state\":null}}"), NOTHING) && m.jobActive() &&
          m.state() == BambuGcodeState::Running,
          "a gcode_state that was rejected changes nothing");
    CHECK(is(send(m, "{\"print\":{\"gcode_state\":\"FAILED\",\"gcode_state\":7}}"), NOTHING) && m.jobActive() &&
          is(send(m, state("FINISH")), {"Finished"}),
          "and the job ends on the next real state");
}

static void testJobPayload() {
    BambuPrintMonitor m(&onEvent, &seen);
    CHECK(is(send(m, project("ftp://a")), {"Started"}) && is(jobsSeen, {"ftp://a Cube Metadata/plate_2.gcode"}), "job A starts");
    send(m, stateLayer("RUNNING", 1));
    send(m, layer(9));
    const std::string b = msg("\"command\":\"project_file\",\"result\":\"SUCCESS\",\"url\":\"ftp://b\",\"param\":\"Metadata/plate_7.gcode\","
                              "\"subtask_name\":\"Ball\"");
    CHECK(is(send(m, b), {"Stopped(9)", "Started"}), "job B arrives while A is still printing");
    CHECK(is(jobsSeen, {"ftp://a Cube Metadata/plate_2.gcode", "ftp://b Ball Metadata/plate_7.gcode"}),
          "the JobStopped showed job A and the JobStarted job B, each while its callback ran");
    CHECK(is(send(m, project("ftp://c")), {"Stopped(0)", "Started"}) &&
          is(jobsSeen, {"ftp://b Ball Metadata/plate_7.gcode", "ftp://c Cube Metadata/plate_2.gcode"}),
          "the same for a job that had not run yet");
    send(m, state("PREPARE"));
    CHECK(is(send(m, state("FINISH")), {"Finished"}) && is(jobsSeen, {"ftp://c Cube Metadata/plate_2.gcode"}), "JobFinished shows the job that finished");

    const std::string longParam = msg("\"command\":\"project_file\",\"result\":\"SUCCESS\",\"url\":\"ftp://d\",\"param\":\"" +
                                      std::string(BambuProject::PARAM_MAX, 'p') + "\"");
    CHECK(is(send(m, longParam), NOTHING) && !lastAccepted && !m.jobPending() && strcmp(m.job().project.url, "ftp://c") == 0,
          "a project_file whose param did not fit is ignored whole: a cut path is no path");
    const std::string fitsParam = msg("\"command\":\"project_file\",\"result\":\"SUCCESS\",\"url\":\"ftp://d\",\"param\":\"" +
                                      std::string(BambuProject::PARAM_MAX - 1, 'p') + "\"");
    CHECK(is(send(m, fitsParam), {"Started"}) && lastAccepted && strlen(m.job().project.param) == BambuProject::PARAM_MAX - 1,
          "one byte shorter and it starts a job");
    CHECK(m.job().subtaskName[0] == '\0' && strcmp(m.job().project.url, "ftp://d") == 0,
          "a project_file without a name does not inherit the name of the job before");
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

// What a callback sees of the monitor's layer, and where a source came from.
struct LayerProbe {
    BambuPrintMonitor* monitor = nullptr;
    std::vector<std::string> seen;
};

static void onProbe(void* context, const BambuPrintEvent& e) {
    LayerProbe& probe = *static_cast<LayerProbe*>(context);
    const int32_t now = probe.monitor->layerNow();
    switch (e.type) {
        case BambuPrintEventType::SpoolRemoved: probe.seen.push_back("Out@" + std::to_string(now)); break;
        case BambuPrintEventType::SpoolInserted: probe.seen.push_back("In@" + std::to_string(now)); break;
        case BambuPrintEventType::LayerChanged: probe.seen.push_back("Layer" + std::to_string(e.layer)); break;
        case BambuPrintEventType::ActiveSourceChanged:
            probe.seen.push_back("Source@" + std::to_string(now) + " from " +
                                 (e.from.valid ? std::to_string(e.from.ams) + "," + std::to_string(e.from.slot) : "none") +
                                 " to " + (e.slot.valid ? std::to_string(e.slot.ams) + "," + std::to_string(e.slot.slot) : "none"));
            break;
        case BambuPrintEventType::JobStopped: probe.seen.push_back("Stopped@" + std::to_string(now)); break;
        default: break;
    }
}

static Events probeSend(BambuPrintMonitor& m, LayerProbe& probe, const std::string& json) {
    static BambuReport report;
    static BambuReportParser parser;
    parser.begin(&report);
    parser.feed(json.data(), json.size());
    parser.finish();
    probe.seen.clear();
    m.update(report);
    return probe.seen;
}

static void testLayerNowInCallbacks() {
    LayerProbe probe;
    BambuPrintMonitor m(&onProbe, &probe);
    probe.monitor = &m;
    probeSend(m, probe, trayWithBits(0, "\"id\":\"0\",\"tray_type\":\"PLA\"", "1"));
    probeSend(m, probe, source(0xFFFF));
    probeSend(m, probe, project());
    probeSend(m, probe, stateLayer("RUNNING", 1));
    CHECK(is(probeSend(m, probe, layer(2)), {"Layer2"}) && m.layerNow() == 2 && m.jobLayer() == 2, "a print at layer 2");
    CHECK(is(probeSend(m, probe, msg("\"gcode_state\":\"PAUSE\",\"layer_num\":3,\"ams\":{\"tray_exist_bits\":\"0\"}")),
             {"Out@3", "Layer3"}),
          "a spool taken out in the report that reaches layer 3 sees layer 3, before LayerChanged");
    CHECK(is(probeSend(m, probe, trayWithBits(0, "\"id\":\"0\",\"tray_type\":\"PLA\"", "1")), {"In@3"}),
          "a report without a layer keeps it");
    CHECK(is(probeSend(m, probe, msg("\"layer_num\":4,\"device\":{\"extruder\":{\"info\":[{\"snow\":1}]}}")),
             {"Source@4 from none to 0,1", "Layer4"}),
          "a source change sees the layer of its report too");
    CHECK(is(probeSend(m, probe, source(0xFFFF)), {"Source@4 from 0,1 to none"}) &&
              is(probeSend(m, probe, source(2)), {"Source@4 from 0,1 to 0,2"}),
          "the source it came from skips 'nothing loaded'");
    CHECK(is(probeSend(m, probe, stateLayer("FAILED", 9)), {"Stopped@4"}) && m.layerNow() == 4,
          "the layer in the report that ends the print is not counted");

    LayerProbe pending;
    BambuPrintMonitor p(&onProbe, &pending);
    pending.monitor = &p;
    probeSend(p, pending, stateLayer("RUNNING", 40));
    probeSend(p, pending, project());
    CHECK(is(probeSend(p, pending, msg("\"layer_num\":41,\"ams\":{\"tray_exist_bits\":\"0\"}")), NOTHING) &&
              p.layerNow() == 0,
          "a job not yet seen busy has no layer");
    CHECK(is(probeSend(p, pending, stateLayer("RUNNING", 1)), {"Layer1"}) && p.layerNow() == 1,
          "its first busy report counts its layer");
}

int main() {
    printf("=== Bambu print monitor tests ===\n");
    testRealPrint();
    testSpoolOutAndBack();
    testPresenceByBits();
    testBitOnlyRemoval();
    testPresenceWithoutBits();
    testSecondPrint();
    testStoppedPrint();
    testStartedMidPrint();
    testJobStart();
    testDuplicatesAndPartials();
    testTrays();
    testPartialSlots();
    testPresenceNotYetKnown();
    testRejectedFields();
    testJobPayload();
    testResetAndNoCallback();
    testLayerNowInCallbacks();
    CHECK(eventFaults == 0, "every event carried the fields of its kind and no others");
    printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
