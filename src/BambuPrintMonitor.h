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
//   TrayChanged          a slot went from empty to holding filament or back,
//                        or its type or colour changed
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
//   - subtask_name in a status report is never used.
// A print that was already under way when the monitor started has no job: it
// raises no job or layer events and runningWithoutJob() says so.
//
// The first report that shows a slot or a source only records it; events are
// for changes. A field missing from a report keeps its last value, since
// older printers send only what changed. A slot that is listed without a
// tray_type is empty.
//
// Pure logic: no heap, no Arduino. The callback runs inside update() and must
// not call back into the monitor's update() or reset().

struct BambuTrayState {
    BambuSlot slot;
    bool loaded;
    bool hasColor;
    uint32_t color;  // 0xRRGGBBAA
    char type[BambuReportSlot::TYPE_MAX];
};

struct BambuJob {
    BambuProject project;
    char subtaskName[BambuReport::SUBTASK_NAME_MAX];
};

enum class BambuPrintEventType : uint8_t {
    JobStarted, LayerChanged, JobFinished, JobStopped, TrayChanged, ActiveSourceChanged
};

struct BambuPrintEvent {
    BambuPrintEventType type;
    // LayerChanged: the layer being printed now, counted from 1.
    // JobStopped: the last layer seen printing, 0 when there was none.
    int32_t layer;
    // TrayChanged: the tray. ActiveSourceChanged: the new source, not valid
    // when nothing is loaded or BambuTray does not know the unit.
    BambuSlot slot;
    uint32_t sourceId;           // ActiveSourceChanged: the printer's own number
    const BambuJob* job;         // job and layer events: unchanged until the next JobStarted
    const BambuTrayState* tray;  // TrayChanged: the tray as it is now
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
        shownLayer_ = NO_LAYER;
        totalLayers_ = 0;
        percent_ = 0;
        sourceKnown_ = false;
        sourceId_ = 0;
        trayCount_ = 0;
        traysDropped_ = false;
        hasJob_ = false;
        memset(&job_, 0, sizeof(job_));
    }

    // False when the report is not usable and was ignored.
    bool update(const BambuReport& report) {
        if (!report.usable()) return false;
        if (report.command == BambuCommand::ProjectFile && isSuccess(report.result)) startJob(report);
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
    int32_t shownLayer_;  // layer_num as last reported, whatever print it belongs to
    int32_t totalLayers_;
    int32_t percent_;

    bool sourceKnown_;
    uint32_t sourceId_;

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
        } else {
            event.job = &job_;
        }
        onEvent_(context_, event);
    }

    // A job that is still open when the next one starts is closed first, so
    // whoever follows the events never holds two jobs.
    void startJob(const BambuReport& report) {
        if (phase_ != Phase::None) emit(BambuPrintEventType::JobStopped, jobLayer_);
        job_.project = report.project;
        memcpy(job_.subtaskName, report.subtaskName, sizeof(job_.subtaskName));
        hasJob_ = true;
        phase_ = Phase::Pending;
        jobLayer_ = 0;
        emit(BambuPrintEventType::JobStarted);
    }

    void updateTrays(const BambuReport& report) {
        for (size_t u = 0; u < report.unitCount; u++) {
            const BambuReportUnit& unit = report.units[u];
            for (size_t s = 0; s < unit.slotCount; s++) updateTray(unit.id, unit.slots[s]);
        }
    }

    // trayCount_ when the tray is not known.
    size_t trayIndex(uint8_t ams, uint8_t slot) const {
        size_t i = 0;
        while (i < trayCount_ && (trays_[i].slot.ams != ams || trays_[i].slot.slot != slot)) i++;
        return i;
    }

    void updateTray(uint8_t unitId, const BambuReportSlot& seen) {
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
            trayCount_++;
        }
        const bool changed = known && differs(*tray, seen);
        tray->loaded = seen.loaded;
        memcpy(tray->type, seen.type, sizeof(tray->type));
        if (seen.hasColor) {
            tray->hasColor = true;
            tray->color = seen.color;
        }
        if (changed) emit(BambuPrintEventType::TrayChanged, 0, tray);
    }

    // The colour of an empty slot means nothing, and a report without a colour
    // leaves the known one standing. A colour not yet known is stored as 0.
    static bool differs(const BambuTrayState& tray, const BambuReportSlot& seen) {
        if (tray.loaded != seen.loaded) return true;
        if (!seen.loaded) return false;
        if (strcmp(tray.type, seen.type) != 0) return true;
        return seen.hasColor && tray.color != seen.color;
    }

    void updateSource(const BambuReport& report) {
        if (!report.hasSourceId) return;
        const bool changed = sourceKnown_ && report.sourceId != sourceId_;
        sourceKnown_ = true;
        sourceId_ = report.sourceId;
        if (changed) emit(BambuPrintEventType::ActiveSourceChanged);
    }

    void updateState(const BambuReport& report) {
        if (report.gcodeState == BambuGcodeState::Unknown) return;
        state_ = report.gcodeState;
        const bool busy = isBusy(state_);
        if (phase_ == Phase::Pending && busy) phase_ = Phase::Active;
        if (phase_ != Phase::Active || busy) return;
        phase_ = Phase::None;
        if (state_ == BambuGcodeState::Finish) emit(BambuPrintEventType::JobFinished);
        else emit(BambuPrintEventType::JobStopped, jobLayer_);
    }

    // A layer number is news only when it differs from the one reported just
    // before. Until layer_num moves it may still be the last layer of the
    // print before, and believing that would book that many layers on the new
    // job.
    void updateLayer(const BambuReport& report) {
        if (!report.hasLayerNum) return;
        const int32_t before = shownLayer_;
        const int32_t layer = report.layerNum;
        shownLayer_ = layer;
        if (phase_ != Phase::Active || !isPrinting(state_)) return;
        if (layer == before || layer < 1 || layer == jobLayer_) return;
        jobLayer_ = layer;
        emit(BambuPrintEventType::LayerChanged, layer);
    }
};

#endif // BAMBU_PRINT_MONITOR_H
