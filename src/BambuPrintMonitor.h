#ifndef BAMBU_PRINT_MONITOR_H
#define BAMBU_PRINT_MONITOR_H

#include "BambuReport.h"
#include "BambuTray.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

// BambuPrintMonitor — turns the reports of a Bambu printer into the few events
// the rest of the firmware acts on (issue #387).
//
// Events, in the order one report can raise them:
//   JobStarted           a project_file message with result SUCCESS
//   SpoolInserted        a spool went into a slot
//   SpoolRemoved         a spool came out of a slot
//   TrayChanged          what a slot is described as changed: it got a type,
//                        lost it, or its type or colour changed
//   ActiveSourceChanged  something else feeds the extruder now
//   LayerChanged         the print moved to another layer
//   JobFinished          the job ran and the printer reached FINISH
//   JobStopped           the job ended any other way: FAILED or IDLE after a
//                        cancelled print
// A job that is still open when the next project_file arrives gets its
// JobStopped just before the new JobStarted, so two jobs are never open at
// once and no job ends twice.
//
// A job is its project_file message and nothing else. Seen on a P3C: right
// after project_file the printer repeats the previous job's name and its
// FINISH state, then goes to PREPARE and RUNNING, and layer_num keeps the
// previous job's last layer all through PREPARE. So:
//   - a new job only counts as running once the printer is seen busy (PREPARE,
//     RUNNING or PAUSE); FINISH, FAILED and IDLE before that belong to the
//     job before it and are ignored;
//   - the layer number that was showing before the print was RUNNING is not
//     believed until it moves (so a print whose first layer has the number
//     the one before ended on reports that layer one layer late);
//   - a job's layer never goes back: a lower layer_num than the job's layer
//     is ignored, so every cut made at a layer (bookings, tray switches,
//     spool changes) sits at or after the rows already booked;
//   - subtask_name in a status report is never used.
// A job also ends when a status report names another task than its
// project_file did (task_id, when both carry one that is not 0): the printer
// is on another print, as after a reconnect that missed a cancel and a print
// started without the scanner. The job is stopped at the last layer seen for
// it, the report counts for no job, and the other print is untracked. A job
// not yet seen busy ignores another task's report that is not busy either:
// that is the print before it, repeated after project_file.
// A print that was already under way when the monitor started has no job: it
// raises no job or layer events and runningWithoutJob() says so.
//
// A tray is `present` when a spool is in the slot and `loaded` when the slot
// is described, and the two do not move together. On a P3C a spool put back
// raises SpoolInserted at once and TrayChanged about 25 seconds later, when
// the AMS has read it; pulling it out raises SpoolRemoved and TrayChanged in
// the same report. A slot can stay present and never be described. All
// events of one tray come together, presence first, and carry the tray as it
// is after the report.
//
// Presence comes from the report's tray_exist_bits. A tray keeps to the bits
// from the first report that has them: a later report without them says
// nothing about presence, and the first bits a tray gets only correct it, with
// no event. Until then, and for good on a unit BambuTray does not know or a
// printer that never sends the bits, present follows loaded.
// presenceKnown says whether a report has said anything about presence yet:
// the bits, a tray_type, or a bare slot. A slot listed with only, say, its
// remaining filament has not, and its present is no more than a default
// until one does; that first word is recorded, not announced.
//
// The first report that shows a slot or a source only records it; events are
// for changes. A field missing from a report keeps its last value, since
// older printers send only what changed, and a field the report rejected
// counts as missing. That holds inside a slot as well: a slot listed with
// only its remaining filament keeps its type and colour. A slot loses its
// description, colour included, when the report gives it an empty tray_type,
// when the report's bit says the slot is empty and no type came with it, or,
// for a tray that never had a bit, when the slot is listed bare. A slot whose
// fields were all rejected is not bare and leaves the tray as it was. A spool that
// the bits alone take out takes its description with it: SpoolRemoved, then
// TrayChanged if it was described.
//
// Within one report the trays and the source come before the state and the
// layer, so their events cannot read the report's state or layer from the
// events that follow: printingNow() and layerNow() already count them.
//
// What an event points to is borrowed. `job` and `tray` point into the
// monitor, which changes them as soon as the callback returns: a JobStopped
// for a job that is being replaced still shows the old job, and the JobStarted
// right after it shows the new one through the same pointer. Take what is
// needed inside the callback; a copy of the event is not a copy of the job or
// the tray.
//
// Pure logic: no heap, no Arduino. The callback runs inside update() and must
// not call back into the monitor's update() or reset().

struct BambuTrayState {
    BambuSlot slot;
    bool present;       // a spool is in the slot
    bool presentByBit;  // present comes from tray_exist_bits, not from the type
    bool presenceKnown; // a report said whether the slot holds a spool
    bool loaded;        // the slot is described: its type is known
    bool hasColor;
    int8_t flatIndex;   // the slot's bit in tray_exist_bits, -1 when BambuTray does not know the unit
    uint32_t color;     // 0xRRGGBBAA
    char type[BambuReportSlot::TYPE_MAX];
};

struct BambuJob {
    BambuProject project;
    char subtaskName[BambuReport::SUBTASK_NAME_MAX];
    char taskId[BambuReport::TASK_ID_MAX];  // empty when project_file had none
};

enum class BambuPrintEventType : uint8_t {
    JobStarted, LayerChanged, JobFinished, JobStopped, TrayChanged, ActiveSourceChanged,
    SpoolInserted, SpoolRemoved
};

struct BambuPrintEvent {
    BambuPrintEventType type;
    // LayerChanged: the layer being printed now, counted from 1.
    // JobStopped: the last layer seen printing, 0 when there was none.
    int32_t layer;
    // Tray and spool events: the tray. ActiveSourceChanged: the new source,
    // not valid when nothing is loaded or BambuTray does not know the unit.
    BambuSlot slot;
    // ActiveSourceChanged: the last known tray that fed before, skipping
    // "nothing loaded"; not valid when there was none.
    BambuSlot from;
    uint32_t sourceId;           // ActiveSourceChanged: the printer's own number
    // Borrowed, good only until the callback returns.
    const BambuJob* job;         // job and layer events: the job the event is about
    const BambuTrayState* tray;  // tray and spool events: the tray as it is now
};

class BambuPrintMonitor {
public:
    using EventFn = void (*)(void* context, const BambuPrintEvent& event);

    static constexpr size_t MAX_TRAYS = BambuReport::MAX_UNITS * BambuReportUnit::MAX_SLOTS;

    BambuPrintMonitor(EventFn onEvent, void* context) : onEvent_(onEvent), context_(context) { reset(); }

    // Forgets the printer: use after the connection was lost for good.
    void reset() {
        phase_ = Phase::None;
        state_ = BambuGcodeState::Unknown;
        jobLayer_ = 0;
        layerNow_ = 0;
        printingNow_ = false;
        shownLayer_ = NO_LAYER;
        totalLayers_ = 0;
        percent_ = 0;
        sourceKnown_ = false;
        sourceId_ = 0;
        lastFed_ = BambuTray::none();
        trayCount_ = 0;
        traysDropped_ = false;
        hasJob_ = false;
        memset(&job_, 0, sizeof(job_));
    }

    // False when the report is not usable and was ignored.
    bool update(const BambuReport& report) {
        if (!report.usable()) return false;
        const bool projectFile = report.hasCommand && report.command == BambuCommand::ProjectFile;
        if (projectFile && report.hasResult && isSuccess(report.result)) startJob(report);
        if (!projectFile) endIfOtherTask(report);
        printingNow_ = printingAfter(report);
        layerNow_ = layerAfter(report);
        updateTrays(report);
        updateSource(report);
        if (report.hasTotalLayers) totalLayers_ = report.totalLayers;
        if (report.hasPercent) percent_ = report.percent;
        updateState(report);
        updateLayer(report);
        return true;
    }

    // Started and not yet seen busy.
    bool jobPending() const { return phase_ == Phase::Pending; }
    bool jobActive() const { return phase_ == Phase::Active; }
    // The printer is busy with a print whose project_file was never seen.
    bool runningWithoutJob() const { return phase_ == Phase::None && isBusy(state_); }

    bool hasJob() const { return hasJob_; }
    // The last job started, also after it has ended.
    const BambuJob& job() const { return job_; }

    BambuGcodeState state() const { return state_; }
    // The last layer of the current job that raised LayerChanged, 0 before the first.
    int32_t jobLayer() const { return jobLayer_; }
    // jobLayer() as it is once the report being applied is through: inside a
    // callback it already counts that report's layer_num. Equal to jobLayer()
    // outside update().
    int32_t layerNow() const { return layerNow_; }
    // The current job is running or paused once the report being applied is
    // through, by the same rule: a report that turns a pending job busy
    // counts already for its own tray and source events.
    bool printingNow() const { return printingNow_; }
    // As last reported; between two prints these still describe the print before.
    int32_t totalLayers() const { return totalLayers_; }
    int32_t percent() const { return percent_; }

    bool sourceKnown() const { return sourceKnown_; }
    BambuSlot activeSource() const { return sourceKnown_ ? BambuTray::fromSourceId(sourceId_) : BambuTray::none(); }

    size_t trayCount() const { return trayCount_; }
    const BambuTrayState* tray(size_t i) const { return i < trayCount_ ? &trays_[i] : nullptr; }
    const BambuTrayState* findTray(uint8_t ams, uint8_t slot) const { return tray(trayIndex(ams, slot)); }
    // More trays were reported than MAX_TRAYS; the extra ones are not tracked.
    bool traysDropped() const { return traysDropped_; }

private:
    enum class Phase : uint8_t { None, Pending, Active };

    static constexpr int32_t NO_LAYER = INT32_MIN;

    EventFn onEvent_;
    void* context_;

    Phase phase_;
    BambuGcodeState state_;
    int32_t jobLayer_;
    int32_t layerNow_;
    bool printingNow_;
    int32_t shownLayer_;  // layer_num as last reported, whatever print it belongs to
    int32_t totalLayers_;
    int32_t percent_;

    bool sourceKnown_;
    uint32_t sourceId_;
    BambuSlot lastFed_;  // the last source that was a known tray

    size_t trayCount_;
    bool traysDropped_;
    bool hasJob_;
    BambuJob job_;
    BambuTrayState trays_[MAX_TRAYS];

    static bool isBusy(BambuGcodeState state) {
        return state == BambuGcodeState::Prepare || isPrinting(state);
    }

    static bool isPrinting(BambuGcodeState state) {
        return state == BambuGcodeState::Running || state == BambuGcodeState::Pause;
    }

    // project_file answers "SUCCESS"; other commands answer "success".
    static bool isSuccess(const char* text) {
        static const char WORD[] = "SUCCESS";
        for (size_t i = 0; i < sizeof(WORD); i++) {
            const char c = text[i];
            const char upper = (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
            if (upper != WORD[i]) return false;
        }
        return true;
    }

    void emit(BambuPrintEventType type, int32_t layer = 0, const BambuTrayState* tray = nullptr) {
        if (!onEvent_) return;
        BambuPrintEvent event = {};
        event.type = type;
        event.layer = layer;
        if (tray) {
            event.tray = tray;
            event.slot = tray->slot;
        } else if (type == BambuPrintEventType::ActiveSourceChanged) {
            event.sourceId = sourceId_;
            event.slot = BambuTray::fromSourceId(sourceId_);
            event.from = lastFed_;
        } else {
            event.job = &job_;
        }
        onEvent_(context_, event);
    }

    // A job that is still open when the next one starts is closed first, so
    // whoever follows the events never holds two jobs. Its JobStopped has to
    // go out before job_ is written: the event shows the job through job_.
    void startJob(const BambuReport& report) {
        if (phase_ != Phase::None) emit(BambuPrintEventType::JobStopped, jobLayer_);
        job_.project = report.project;
        memset(job_.subtaskName, 0, sizeof(job_.subtaskName));
        if (report.hasSubtaskName) memcpy(job_.subtaskName, report.subtaskName, sizeof(job_.subtaskName));
        memset(job_.taskId, 0, sizeof(job_.taskId));
        if (report.hasTaskId) memcpy(job_.taskId, report.taskId, sizeof(job_.taskId));
        hasJob_ = true;
        phase_ = Phase::Pending;
        jobLayer_ = 0;
        layerNow_ = 0;
        printingNow_ = false;
        emit(BambuPrintEventType::JobStarted);
    }

    // "0" is what a print without a cloud task may carry: it names nothing.
    static bool namesTask(const char* id) { return id[0] != '\0' && strcmp(id, "0") != 0; }

    void endIfOtherTask(const BambuReport& report) {
        if (phase_ == Phase::None || !report.hasTaskId || !namesTask(report.taskId) || !namesTask(job_.taskId)) return;
        if (strcmp(report.taskId, job_.taskId) == 0) return;
        const bool busy = report.hasGcodeState && isBusy(report.gcodeState);
        if (phase_ == Phase::Pending && !busy) return;
        phase_ = Phase::None;
        emit(BambuPrintEventType::JobStopped, jobLayer_);
    }

    // The bits cover every slot, also those this report does not list, so
    // every known tray gets a second look. It changes nothing for a tray that
    // was listed, nor when the report has no bits. A tray found empty here had
    // no type in this report, so its description goes.
    void updateTrays(const BambuReport& report) {
        for (size_t u = 0; u < report.unitCount; u++) {
            const BambuReportUnit& unit = report.units[u];
            for (size_t s = 0; s < unit.slotCount; s++) updateTray(report, unit.id, unit.slots[s]);
        }
        for (size_t i = 0; i < trayCount_; i++) {
            BambuTrayState* tray = &trays_[i];
            const BambuTrayState before = *tray;
            if (!updatePresence(report, tray, true, false)) continue;
            if (!tray->present) forget(tray);
            emitPresence(tray);
            if (differs(before, *tray)) emit(BambuPrintEventType::TrayChanged, 0, tray);
        }
    }

    // The number BambuTray::fromFlatIndex() turns back into this slot.
    static int8_t flatIndexOf(uint8_t ams, uint8_t slot) {
        for (int flat = 0; flat < BambuReport::TRAY_BITS; flat++) {
            if (BambuTray::same(BambuTray::fromFlatIndex(flat), {ams, slot, true})) return static_cast<int8_t>(flat);
        }
        return -1;
    }

    // True when presence changed and that is news: the caller emits it.
    // `said` is true when the slot itself said whether it is empty.
    static bool updatePresence(const BambuReport& report, BambuTrayState* tray, bool announce, bool said) {
        const bool byBit = hasBit(report, *tray);
        if (!byBit && tray->presentByBit) return false;
        const bool present = byBit ? report.spoolPresent(tray->flatIndex) : tray->loaded;
        const bool news =
            announce && tray->presenceKnown && present != tray->present && byBit == tray->presentByBit;
        tray->present = present;
        tray->presentByBit = byBit;
        if (byBit || said) tray->presenceKnown = true;
        return news;
    }

    void emitPresence(const BambuTrayState* tray) {
        emit(tray->present ? BambuPrintEventType::SpoolInserted : BambuPrintEventType::SpoolRemoved, 0, tray);
    }

    // trayCount_ when the tray is not known.
    size_t trayIndex(uint8_t ams, uint8_t slot) const {
        size_t i = 0;
        while (i < trayCount_ && (trays_[i].slot.ams != ams || trays_[i].slot.slot != slot)) i++;
        return i;
    }

    void updateTray(const BambuReport& report, uint8_t unitId, const BambuReportSlot& seen) {
        const size_t at = trayIndex(unitId, seen.index);
        const bool known = at < trayCount_;
        if (!known && trayCount_ >= MAX_TRAYS) {
            traysDropped_ = true;
            return;
        }
        BambuTrayState* tray = &trays_[at];
        if (!known) {
            memset(tray, 0, sizeof(*tray));
            tray->slot = {unitId, seen.index, true};
            tray->flatIndex = flatIndexOf(unitId, seen.index);
            trayCount_++;
        }
        const BambuTrayState before = *tray;
        describe(report, tray, seen);
        if (updatePresence(report, tray, known, seen.hasType || seen.bare())) emitPresence(tray);
        if (known && differs(before, *tray)) emit(BambuPrintEventType::TrayChanged, 0, tray);
    }

    // Only what the slot object says is taken over. A slot that is emptied
    // keeps no colour, not even one listed with the empty type.
    static void describe(const BambuReport& report, BambuTrayState* tray, const BambuReportSlot& seen) {
        if (seen.hasType ? !seen.loaded : emptied(report, *tray, seen)) {
            forget(tray);
            return;
        }
        if (seen.hasColor) {
            tray->hasColor = true;
            tray->color = seen.color;
        }
        if (seen.hasType) {
            tray->loaded = true;
            memcpy(tray->type, seen.type, sizeof(tray->type));
        }
    }

    static void forget(BambuTrayState* tray) {
        tray->loaded = false;
        tray->hasColor = false;
        tray->color = 0;
        memset(tray->type, 0, sizeof(tray->type));
    }

    // A slot listed without a tray_type: is that because it is empty? The bit
    // says so when this report has one. A tray that goes by its bit is not
    // judged without it. Otherwise a slot with nothing but an id and a state
    // is how a printer shows an empty slot, and a slot with any other field,
    // read or rejected, is a partial update.
    static bool emptied(const BambuReport& report, const BambuTrayState& tray, const BambuReportSlot& seen) {
        if (hasBit(report, tray)) return !report.spoolPresent(tray.flatIndex);
        return !tray.presentByBit && seen.bare();
    }

    static bool hasBit(const BambuReport& report, const BambuTrayState& tray) {
        return report.hasTrayExistBits && tray.flatIndex >= 0;
    }

    // The colour of an undescribed slot means nothing. A colour not yet known
    // is stored as 0, so a colour of 0 becoming known is told by hasColor.
    static bool differs(const BambuTrayState& before, const BambuTrayState& now) {
        if (before.loaded != now.loaded) return true;
        return now.loaded && (strcmp(before.type, now.type) != 0 || before.hasColor != now.hasColor ||
                              before.color != now.color);
    }

    void updateSource(const BambuReport& report) {
        if (!report.hasSourceId) return;
        const bool changed = sourceKnown_ && report.sourceId != sourceId_;
        sourceKnown_ = true;
        sourceId_ = report.sourceId;
        if (changed) emit(BambuPrintEventType::ActiveSourceChanged);
        const BambuSlot now = BambuTray::fromSourceId(sourceId_);
        if (now.valid) lastFed_ = now;
    }

    void updateState(const BambuReport& report) {
        if (!report.hasGcodeState || report.gcodeState == BambuGcodeState::Unknown) return;
        state_ = report.gcodeState;
        const bool busy = isBusy(state_);
        if (phase_ == Phase::Pending && busy) phase_ = Phase::Active;
        if (phase_ != Phase::Active || busy) return;
        phase_ = Phase::None;
        if (state_ == BambuGcodeState::Finish) emit(BambuPrintEventType::JobFinished);
        else emit(BambuPrintEventType::JobStopped, jobLayer_);
    }

    // After this report's state the job is active (a pending one turns
    // active on a busy state in this report) and running or paused.
    bool printingAfter(const BambuReport& report) const {
        const bool newState = report.hasGcodeState && report.gcodeState != BambuGcodeState::Unknown;
        const BambuGcodeState state = newState ? report.gcodeState : state_;
        const bool active = phase_ == Phase::Active || (phase_ == Phase::Pending && newState && isBusy(state));
        return active && isPrinting(state);
    }

    // The job's layer once this report is through, counted only while the job
    // prints (printingNow_ is already this report's). A layer number is news
    // only when it differs from the one reported just before. Until layer_num
    // moves it may still be the last layer of the print before, and believing
    // that would book that many layers on the new job. A lower number than
    // the job's layer is not news either: the rows below the job's layer may
    // be booked already, and a cut below them would split grams one way when
    // the usage table came early and another way when it came late.
    int32_t layerAfter(const BambuReport& report) const {
        if (!report.hasLayerNum || !printingNow_) return jobLayer_;
        const int32_t layer = report.layerNum;
        if (layer == shownLayer_ || layer < 1 || layer <= jobLayer_) return jobLayer_;
        return layer;
    }

    void updateLayer(const BambuReport& report) {
        if (report.hasLayerNum) shownLayer_ = report.layerNum;
        if (layerNow_ == jobLayer_) return;
        jobLayer_ = layerNow_;
        emit(BambuPrintEventType::LayerChanged, jobLayer_);
    }
};

#endif // BAMBU_PRINT_MONITOR_H
