#ifdef SPOOLSENSE_BAMBU

#include "BambuManager.h"

#include <Preferences.h>
#include <esp_heap_caps.h>
#include <new>

#include "ApplicationManager.h"
#include "BambuJobFetch.h"
#include "BambuLink.h"
#include "BambuLinkStore.h"
#include "BambuMatch.h"
#include "BambuScreenLayout.h"
#include "DeductionManager.h"
#include "LogBuffer.h"
#include "SpoolmanManager.h"
#include "TaskUtils.h"
#include "WebServerManager.h"

// A print that ended before its table arrived, kept when the next print
// started: what settling and booking it needs, as it was at that moment.
struct BambuManager::EndedJob {
    bool waiting = false;
    uint32_t serial = 0;
    bool finished = false;  // else stopped at stopLayer
    int32_t stopLayer = 0;
    int32_t layer = 0;
    BambuJob job = {};
    BambuTrayLinks links;
    BambuSpoolShares shares;
    BambuFeedSwaps swaps;
};

struct BambuManager::Work {
    BambuReportParser parser;
    BambuReport report;
    BambuPrintMonitor monitor;
    BambuJob fetchJob;            // the download task's own copy of the job it is fetching
    BambuSpoolShares shares;      // link changes during the current print
    BambuFeedSwaps swaps;         // backup trays that took over a filament during the current print
    BambuTrayLinks linksBefore;   // the links just before a change
    EndedJob ended[MAX_ENDED];    // settled oldest first
    Booking bookings[MAX_BOOKINGS] = {};  // settled, for the download task to book
    size_t bookingCount = 0;
    Unbooked unbooked[MAX_BOOKINGS] = {};  // download task only: stored, Spoolman did not take them

    Work(BambuPrintMonitor::EventFn onEvent, void* context) : monitor(onEvent, context) {}
};

namespace {

const char* const NVS_NAMESPACE = "bambu";
const char* const NVS_LINKS = "links";
const char* const NVS_NOTES = "notes";

class Locked {
public:
    explicit Locked(SemaphoreHandle_t lock) : lock_(lock) { xSemaphoreTakeRecursive(lock_, portMAX_DELAY); }
    ~Locked() { xSemaphoreGiveRecursive(lock_); }
    Locked(const Locked&) = delete;
    Locked& operator=(const Locked&) = delete;

private:
    SemaphoreHandle_t lock_;
};

void* psramAlloc(size_t size) {
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

// The tray links take upper-case hex only. False for an empty or over-long uid.
bool normalUid(const char* in, char out[BambuSpoolNote::UID_MAX + 1]) {
    if (!in || in[0] == '\0') return false;
    size_t i = 0;
    for (; in[i] != '\0'; i++) {
        if (i == BambuSpoolNote::UID_MAX) return false;
        out[i] = static_cast<char>(toupper(static_cast<unsigned char>(in[i])));
    }
    out[i] = '\0';
    return true;
}

void copyText(char* out, size_t size, const char* in) {
    snprintf(out, size, "%s", in ? in : "");
}

bool before(const BambuScreenTray& a, const BambuScreenTray& b) {
    return a.ams != b.ams ? a.ams < b.ams : a.slot < b.slot;
}

bool busyState(BambuGcodeState state) {
    return state == BambuGcodeState::Prepare || state == BambuGcodeState::Running || state == BambuGcodeState::Pause;
}

}  // namespace

BambuManager& BambuManager::getInstance() {
    static BambuManager instance;
    return instance;
}

bool BambuManager::begin(const char* printerSerial) {
    if (work_) return true;
    if (!printerSerial || printerSerial[0] == '\0' || strlen(printerSerial) > BambuLinkStore::SERIAL_MAX) {
        LogBuffer::getInstance().logPrintf("BambuManager: no usable printer serial, print tracking is off\n");
        startFailed_ = true;
        return false;
    }
    copyText(printerSerial_, sizeof(printerSerial_), printerSerial);
    lock_ = xSemaphoreCreateRecursiveMutex();
    saveLock_ = xSemaphoreCreateMutex();
    void* workMem = psramAlloc(sizeof(Work));
    void* fetchMem = psramAlloc(sizeof(BambuJobFetch));
    if (!lock_ || !saveLock_ || !workMem || !fetchMem) {
        LogBuffer::getInstance().logPrintf("BambuManager: no memory, print tracking is off\n");
        return abandonBegin(workMem, fetchMem);
    }
    fetch_ = new (fetchMem) BambuJobFetch();
    if (!fetch_->begin()) {
        LogBuffer::getInstance().logPrintf("BambuManager: %s\n", fetch_->error());
        return abandonBegin(workMem, fetchMem);
    }
    loadLinks();

    const BaseType_t rc =
        createTaskWithAffinity(fetchTaskEntry, "BambuFetch", FETCH_TASK_STACK, this, 1, &fetchTask_, 1);
    if (!taskCreationSucceeded(rc, &fetchTask_)) {
        LogBuffer::getInstance().logPrintf("BambuManager: download task not started (rc=%ld)\n",
                                           static_cast<long>(rc));
        fetchTask_ = nullptr;
        return abandonBegin(workMem, fetchMem);
    }
    // Last: work_ is what tells the other tasks the manager is running.
    work_ = new (workMem) Work(onPrintEvent, this);
    BambuLink::getInstance().setHandler(onLinkMessage, this);
    BambuLink::getInstance().setStateHandler(onLinkState, this);
    return true;
}

// Gives back what begin() made before it failed; no other task has seen any of it.
bool BambuManager::abandonBegin(void* workMem, void* fetchMem) {
    if (fetch_) fetch_->~BambuJobFetch();
    fetch_ = nullptr;
    if (fetchMem) heap_caps_free(fetchMem);
    if (workMem) heap_caps_free(workMem);
    if (lock_) vSemaphoreDelete(lock_);
    if (saveLock_) vSemaphoreDelete(saveLock_);
    lock_ = saveLock_ = nullptr;
    startFailed_ = true;
    return false;
}

void BambuManager::loadLinks() {
    Preferences prefs;
    if (!prefs.begin(NVS_NAMESPACE, true)) return;  // nothing was ever saved
    uint8_t blob[BambuSpoolNotes::MAX_BLOB_SIZE];
    static_assert(sizeof(blob) >= BambuLinkStore::MAX_BLOB_SIZE, "one buffer serves both tables");
    size_t size = prefs.getBytes(NVS_LINKS, blob, sizeof(blob));
    if (size > 0) {
        LogBuffer& log = LogBuffer::getInstance();
        const BambuLinkStore::Loaded loaded = BambuLinkStore::load(blob, size, printerSerial_, &links_);
        switch (loaded) {
            case BambuLinkStore::Loaded::Links:
                break;
            case BambuLinkStore::Loaded::OtherPrinter:
                log.logPrintf("BambuManager: stored tray links are for another printer, starting empty\n");
                break;
            case BambuLinkStore::Loaded::NoPrinter:
                log.logPrintf("BambuManager: stored tray links name no printer, starting empty\n");
                break;
            case BambuLinkStore::Loaded::Unreadable:
                log.logPrintf("BambuManager: stored tray links were not readable, starting empty\n");
                break;
        }
        // Written again for this printer, with the notes pruned below.
        if (loaded != BambuLinkStore::Loaded::Links) saveLinks_ = saveNotes_ = true;
    }
    size = prefs.getBytes(NVS_NOTES, blob, sizeof(blob));
    if (size > 0) notes_.load(blob, size);
    prefs.end();
    notes_.prune([this](const char* uid) { return links_.slotFor(uid).valid; });
    LogBuffer::getInstance().logPrintf("BambuManager: %u tray links loaded\n", static_cast<unsigned>(links_.count()));
}

// Writes what changed since the last call. Never called with lock_ held: an
// NVS write takes milliseconds and the web server waits on lock_.
void BambuManager::flushSaves() {
    uint8_t linkBlob[BambuLinkStore::MAX_BLOB_SIZE];
    uint8_t noteBlob[BambuSpoolNotes::MAX_BLOB_SIZE];
    xSemaphoreTake(saveLock_, portMAX_DELAY);
    size_t linkSize = 0;
    size_t noteSize = 0;
    bool links = false;
    bool notes = false;
    {
        Locked hold(lock_);
        links = saveLinks_;
        notes = saveNotes_;
        saveLinks_ = saveNotes_ = false;
        if (links) linkSize = BambuLinkStore::save(links_, printerSerial_, linkBlob, sizeof(linkBlob));
        if (notes) noteSize = notes_.save(noteBlob, sizeof(noteBlob));
    }
    if (links || notes) {
        bool linksSaved = !links;
        bool notesSaved = !notes;
        Preferences prefs;
        if (prefs.begin(NVS_NAMESPACE, false)) {
            if (links) linksSaved = linkSize > 0 && prefs.putBytes(NVS_LINKS, linkBlob, linkSize) == linkSize;
            if (notes) notesSaved = prefs.putBytes(NVS_NOTES, noteBlob, noteSize) == noteSize;
            prefs.end();
        }
        LogBuffer& log = LogBuffer::getInstance();
        if (linksSaved && notesSaved) {
            if (saveFailLogged_) log.logPrintf("BambuManager: tray links saved again\n");
            saveFailLogged_ = false;
        } else {
            {
                // Set again, not restored: a change made meanwhile is in the
                // table the next call writes. Every report makes that call.
                Locked hold(lock_);
                if (!linksSaved) saveLinks_ = true;
                if (!notesSaved) saveNotes_ = true;
            }
            const uint32_t now = millis();
            if (!saveFailLogged_ || now - saveFailLoggedMs_ >= SAVE_FAIL_LOG_MS) {
                log.logPrintf("BambuManager: %s could not be saved, trying again\n",
                              linksSaved ? "spool notes" : notesSaved ? "tray links" : "tray links and spool notes");
                saveFailLogged_ = true;
                saveFailLoggedMs_ = now;
            }
        }
    }
    xSemaphoreGive(saveLock_);
}

// Saves what changed and tells the app task when the screen is stale. Never
// called with lock_ held.
void BambuManager::publishChanges() {
    flushSaves();
    bool dirty;
    {
        Locked hold(lock_);
        dirty = screenDirty_;
        screenDirty_ = false;
    }
    if (!dirty || screenPosted_.exchange(true)) return;
    AppMessage msg = {};
    msg.type = AppMessageType::BAMBU_SCREEN;
    if (ApplicationManager::getInstance().sendMessage(msg)) return;
    // The app queue is full: the next call tries again.
    screenPosted_ = false;
    Locked hold(lock_);
    screenDirty_ = true;
}

void BambuManager::onLinkMessage(const uint8_t* payload, size_t len, void* self) {
    BambuManager* manager = static_cast<BambuManager*>(self);
    Work& work = *manager->work_;
    work.parser.begin(&work.report);
    work.parser.feed(reinterpret_cast<const char*>(payload), len);
    work.parser.finish();
    {
        // The web server and the app task read the monitor's trays under this lock.
        Locked hold(manager->lock_);
        work.monitor.update(work.report);
        manager->afterReport();
    }
    manager->publishChanges();
}

void BambuManager::onLinkState(bool, void* self) {
    BambuManager* manager = static_cast<BambuManager*>(self);
    {
        Locked hold(manager->lock_);
        manager->screenDirty_ = true;
    }
    manager->publishChanges();
}

void BambuManager::refreshScreen() {
    if (!work_) return;
    {
        Locked hold(lock_);
        if (!reported_) return;
        screenDirty_ = true;
    }
    publishChanges();
}

void BambuManager::expireStaging() {
    if (!work_) return;
    {
        Locked hold(lock_);
        expireStagingLocked(millis());
        // Before the first report the printer view is not drawn yet. A redraw
        // a full app queue turned away is posted again from here.
        if (!reported_ || !screenDirty_) return;
    }
    publishChanges();
}

// Caller holds lock_.
bool BambuManager::expireStagingLocked(uint32_t now) {
    if (!links_.expireStaging(now)) return false;
    LogBuffer::getInstance().logPrintf("BambuManager: scanned spool %s was not put in a tray in time\n",
                                       stagedNote_.uid);
    stagedNote_ = {};
    screenDirty_ = true;
    return true;
}

// Caller holds lock_.
void BambuManager::afterReport() {
    const BambuPrintMonitor& monitor = work_->monitor;
    if (!reported_) {
        reported_ = true;
        screenDirty_ = true;
    }
    if (links_.awaitingCheck()) {
        // Links stored before this boot are checked tray by tray, as soon as
        // a report says whether the tray holds a spool: one the printer now
        // shows empty lost its spool while the scanner was off.
        linksChanging();
        bool changed = false;
        for (size_t i = 0; i < monitor.trayCount(); i++) {
            const BambuTrayState* tray = monitor.tray(i);
            if (tray->presenceKnown && links_.reconcile(tray->slot, tray->present)) changed = true;
        }
        if (changed) {
            LogBuffer::getInstance().logPrintf("BambuManager: dropped links of trays that are empty now\n");
            linksChanged();
        }
    }
    // The active tray is drawn as the printing card; the first source a
    // report gives raises no event, so its arrival is caught here.
    const BambuSlot source = monitor.activeSource();
    if (source.valid != sourceShown_.valid || (source.valid && !BambuTray::same(source, sourceShown_))) {
        sourceShown_ = source;
        screenDirty_ = true;
    }
    // A print the scanner did not see start raises no event.
    const bool untracked = monitor.runningWithoutJob();
    if (untracked != untrackedShown_) {
        untrackedShown_ = untracked;
        screenDirty_ = true;
    }
    const uint32_t now = millis();
    expireStagingLocked(now);
    links_.expireRemovals(now);
}

void BambuManager::onPrintEvent(void* self, const BambuPrintEvent& event) {
    static_cast<BambuManager*>(self)->handleEvent(event);
}

// Runs on the link task with lock_ held (the report is being applied).
void BambuManager::handleEvent(const BambuPrintEvent& event) {
    Locked hold(lock_);
    screenDirty_ = true;
    LogBuffer& log = LogBuffer::getInstance();
    switch (event.type) {
        case BambuPrintEventType::JobStarted:
            startJob(*event.job);
            break;
        case BambuPrintEventType::LayerChanged:
            layer_ = event.layer;
            if (tableReady_) tracker_.onLayer(event.layer);
            break;
        case BambuPrintEventType::JobFinished:
            finished_ = true;
            settleIfEnded();
            break;
        case BambuPrintEventType::JobStopped:
            stopped_ = true;
            stopLayer_ = event.layer;
            settleIfEnded();
            break;
        case BambuPrintEventType::TrayChanged:
            if (event.tray) {
                log.logPrintf("BambuManager: tray AMS %u slot %u now %s %s\n", event.slot.ams, event.slot.slot + 1,
                              event.tray->loaded ? "holds" : "has no type", event.tray->loaded ? event.tray->type : "");
            }
            break;
        case BambuPrintEventType::SpoolInserted:
            trayFilled(event.slot);
            break;
        case BambuPrintEventType::SpoolRemoved:
            log.logPrintf("BambuManager: spool taken out of AMS %u slot %u\n", event.slot.ams, event.slot.slot + 1);
            linksChanging();
            if (links_.onTrayEmptied(event.slot, millis())) linksChanged();
            break;
        case BambuPrintEventType::ActiveSourceChanged:
            if (event.slot.valid) {
                log.logPrintf("BambuManager: printer now feeds from AMS %u slot %u\n", event.slot.ams,
                              event.slot.slot + 1);
                feedChanged(event);
                loadedOutsidePrint(event.slot);
            }
            break;
    }
}

// Caller holds lock_.
void BambuManager::trayFilled(const BambuSlot& slot) {
    LogBuffer& log = LogBuffer::getInstance();
    linksChanging();
    const BambuFillResult result = links_.onTrayFilled(slot, millis());
    switch (result.outcome) {
        case BambuFillOutcome::Linked: {
            const BambuSpool spool = links_.spoolFor(slot);
            if (strcmp(spool.uid, stagedNote_.uid) == 0) {
                // A tag's nominal size is what a full spool holds: the grams
                // this scanner tracked for the spool stay.
                const BambuSpoolNote* known = notes_.find(spool.uid);
                const int32_t grams = stagedGramsNominal_ && known && known->gramsLeft != BambuSpoolNote::GRAMS_UNKNOWN
                                          ? known->gramsLeft
                                          : stagedNote_.gramsLeft;
                notes_.set(spool.uid, stagedNote_.type, grams, stagedNote_.hasColor ? stagedNote_.color : nullptr);
            }
            stagedNote_ = {};
            log.logPrintf("BambuManager: spool %s is now in AMS %u slot %u\n", spool.uid, slot.ams, slot.slot + 1);
            linksChanged();
            break;
        }
        case BambuFillOutcome::Returned: {
            const BambuSpool spool = links_.spoolFor(slot);
            log.logPrintf("BambuManager: spool %s is back in AMS %u slot %u, link kept\n", spool.uid, slot.ams,
                          slot.slot + 1);
            linksChanged();
            break;
        }
        case BambuFillOutcome::TableFull:
            stagedNote_ = {};
            log.logPrintf("BambuManager: no room for another tray link, AMS %u slot %u stays unlinked\n", slot.ams,
                          slot.slot + 1);
            break;
        case BambuFillOutcome::UnknownSpool:
            log.logPrintf("BambuManager: a spool that was not scanned went into AMS %u slot %u\n", slot.ams,
                          slot.slot + 1);
            if (result.changed) linksChanged();
            break;
        case BambuFillOutcome::Ignored:
            break;
    }
}

// Caller holds lock_. The AMS 3P keeps a slot's "spool present" bit on while
// a spool is swapped (seen on a P3C: no bit or state change through an unload,
// a swap and a load), so it never reports a spool going in. Loading filament
// from a slot by hand is the step that follows a swap there, so with a scan
// waiting, a load outside a print links the scan to that slot. During a print
// the printer loads trays itself and nothing is linked.
void BambuManager::loadedOutsidePrint(const BambuSlot& slot) {
    if (!links_.staged(millis()) || printerBusy()) return;
    LogBuffer::getInstance().logPrintf("BambuManager: filament loaded from AMS %u slot %u with a scan waiting\n",
                                       slot.ams, slot.slot + 1);
    trayFilled(slot);
}

// Caller holds lock_. A followed print that goes on from a tray no filament
// was planned on has switched to a backup tray: from this layer on, the
// filament's grams belong to that tray (BambuFeedSwaps).
void BambuManager::feedChanged(const BambuPrintEvent& event) {
    // printingNow() counts the report being applied: a switch in the report
    // that first shows the print running belongs to the print.
    if (!following() || !work_->monitor.printingNow()) return;
    const BambuProject& project = job_.project;
    const int32_t layer = work_->monitor.layerNow();
    const bool dropped = work_->swaps.dropped();
    const size_t moved = work_->swaps.onFeed(project.filamentSlots, project.filamentCount, event.from, event.slot, layer);
    LogBuffer& log = LogBuffer::getInstance();
    if (moved > 0) {
        log.logPrintf("BambuManager: AMS %u slot %u took over from AMS %u slot %u at layer %ld\n", event.slot.ams,
                      event.slot.slot + 1, event.from.ams, event.from.slot + 1, static_cast<long>(layer));
    }
    if (!dropped && work_->swaps.dropped()) {
        log.logPrintf("BambuManager: too many tray switches in this print to keep apart, grams from layer %ld on "
                      "are not booked\n",
                      static_cast<long>(layer));
    }
}

// Caller holds lock_. A print is followed and its usage is not settled yet.
bool BambuManager::following() const {
    return phase_ == Phase::Fetching || (phase_ == Phase::Tracking && !tracker_.closed());
}

// Caller holds lock_. Asks the printer, not this manager's phase: a print
// with no file link, also one right after a tracked print, has no phase here.
// The report being applied counts too: a source change is raised before the
// report's own state reaches the monitor.
bool BambuManager::printerBusy() const {
    const BambuPrintMonitor& monitor = work_->monitor;
    const BambuReport& report = work_->report;
    return monitor.jobPending() || monitor.jobActive() || monitor.runningWithoutJob() || busyState(monitor.state()) ||
           (report.hasGcodeState && busyState(report.gcodeState));
}

// Caller holds lock_. True while the report being applied ends the followed
// print: the monitor raises its tray events before the end, so a spool taken
// out in that report still printed every layer.
bool BambuManager::reportEndsPrint() const {
    const BambuReport& report = work_->report;
    return work_->monitor.jobActive() && report.hasGcodeState && report.gcodeState != BambuGcodeState::Unknown &&
           !busyState(report.gcodeState);
}

// Caller holds lock_. Call before the links change, then linksChanged().
void BambuManager::linksChanging() {
    work_->linksBefore = links_;
}

// Caller holds lock_.
void BambuManager::linksChanged() {
    // While a print is followed, the grams a tray used so far belong to the
    // spool that was linked until now. The layer is the one the report being
    // applied carries: its tray events come before its LayerChanged.
    if (following()) {
        const int32_t layer =
            finished_ || stopped_ || reportEndsPrint() ? BambuSpoolShares::AFTER_END : work_->monitor.layerNow();
        if (!work_->shares.noteChanges(work_->linksBefore, links_, layer)) {
            LogBuffer::getInstance().logPrintf(
                "BambuManager: too many tray changes in this print to keep apart, later grams of the changed tray "
                "are not booked\n");
        }
    }
    // A spool that is out of its tray keeps its note while it may come back.
    const uint32_t now = millis();
    notes_.prune([this, now](const char* uid) { return links_.holds(uid, now); });
    saveLinks_ = saveNotes_ = true;
    screenDirty_ = true;
}

void BambuManager::onSpoolScanned(const char* uid, int32_t spoolmanId, const char* type, int32_t gramsLeft,
                                  const uint8_t* rgb, bool gramsNominal) {
    char id[BambuSpoolNote::UID_MAX + 1];
    if (!work_ || !normalUid(uid, id)) return;
    {
        Locked hold(lock_);
        const uint32_t now = millis();
        if (!links_.onScan(id, spoolmanId, now)) return;
        stagedNote_ = {};
        copyText(stagedNote_.uid, sizeof(stagedNote_.uid), id);
        copyText(stagedNote_.type, sizeof(stagedNote_.type), type);
        stagedNote_.gramsLeft = gramsLeft < 0 ? BambuSpoolNote::GRAMS_UNKNOWN : gramsLeft;
        stagedGramsNominal_ = gramsNominal && gramsLeft >= 0;
        if (rgb) {
            stagedNote_.hasColor = true;
            memcpy(stagedNote_.color, rgb, sizeof(stagedNote_.color));
        }
        stagedAtMs_ = now;
        screenDirty_ = true;
    }
    LogBuffer::getInstance().logPrintf("BambuManager: spool %s scanned, the next tray that gets a spool is its tray\n",
                                       id);
    publishChanges();
}

void BambuManager::onSpoolInfo(const char* uid, const char* type, int32_t gramsLeft, const uint8_t* rgb) {
    char id[BambuSpoolNote::UID_MAX + 1];
    if (!work_ || !normalUid(uid, id)) return;
    {
        Locked hold(lock_);
        if (strcmp(stagedNote_.uid, id) == 0) {
            if (gramsLeft >= 0) {
                stagedNote_.gramsLeft = gramsLeft;
                stagedGramsNominal_ = false;
            }
            if (stagedNote_.type[0] == '\0') copyText(stagedNote_.type, sizeof(stagedNote_.type), type);
            if (rgb && !stagedNote_.hasColor) {
                stagedNote_.hasColor = true;
                memcpy(stagedNote_.color, rgb, sizeof(stagedNote_.color));
            }
            screenDirty_ = true;
        }
        const BambuSpoolNote* known = notes_.find(id);
        if (known) {
            bool changed = false;
            if (known->type[0] == '\0' && type && type[0] != '\0') changed = notes_.setType(id, type);
            if (gramsLeft >= 0 && notes_.setGrams(id, gramsLeft)) changed = true;
            if (rgb && !notes_.find(id)->hasColor && notes_.setColor(id, rgb)) changed = true;
            if (changed) saveNotes_ = screenDirty_ = true;
        }
    }
    publishChanges();
}

// Caller holds lock_.
void BambuManager::startJob(const BambuJob& job) {
    keepEndedJob();
    job_ = job;
    jobSerial_++;
    phase_ = Phase::Fetching;
    tableReady_ = false;
    finished_ = stopped_ = false;
    stopLayer_ = layer_ = 0;
    error_[0] = '\0';
    work_->shares.clear();
    work_->swaps.clear();
    LogBuffer::getInstance().logPrintf("BambuManager: print '%s' started, %u filaments, fetching %s\n",
                                       job.subtaskName, job.project.filamentCount, job.project.param);
    xTaskNotify(fetchTask_, NOTIFY_FETCH, eSetBits);
}

// Caller holds lock_. The print being replaced ended while its table was
// still on its way: it is kept, with the links as they are now, so it can be
// settled when the table comes. MAX_ENDED are kept.
void BambuManager::keepEndedJob() {
    if (phase_ != Phase::Fetching || !(finished_ || stopped_)) return;
    LogBuffer& log = LogBuffer::getInstance();
    EndedJob* slot = nullptr;
    for (EndedJob& kept : work_->ended) {
        if (!kept.waiting) slot = &kept;
    }
    if (!slot) {
        log.logPrintf("BambuManager: print '%s' ended before its usage table arrived, and %u earlier prints still "
                      "wait for theirs: its grams are not booked\n",
                      job_.subtaskName, static_cast<unsigned>(MAX_ENDED));
        return;
    }
    EndedJob& ended = *slot;
    ended.waiting = true;
    ended.serial = jobSerial_;
    ended.finished = finished_;
    ended.stopLayer = stopLayer_;
    ended.layer = layer_;
    ended.job = job_;
    ended.links = links_;
    ended.shares = work_->shares;
    ended.swaps = work_->swaps;
    log.logPrintf("BambuManager: print '%s' ended before its usage table arrived; it is settled when the table comes\n",
                  job_.subtaskName);
}

void BambuManager::fetchTaskEntry(void* self) {
    static_cast<BambuManager*>(self)->fetchLoop();
}

void BambuManager::fetchLoop() {
    for (;;) {
        TickType_t wait = portMAX_DELAY;
        if (waitForOta_) {
            wait = pdMS_TO_TICKS(OTA_POLL_MS);
        } else if (retryBookings_ || unbookedCount_ > 0) {
            wait = pdMS_TO_TICKS(BOOKING_RETRY_MS);
        }
        xTaskNotifyWait(0, UINT32_MAX, nullptr, wait);
        // A print that ended while its file was still being read is settled
        // by fetchNext itself; its bookings go out before the next download.
        while (fetchNext()) {
            runBookings();
            publishChanges();
        }
        runBookings();
        retryUnbooked();
        publishChanges();
    }
}

// Runs on the download task. Fetches one table: a kept ended print's first,
// then the current print's. False when no print waits for one, or when a
// firmware update has the network: the table is fetched after it.
bool BambuManager::fetchNext() {
    uint32_t serial;
    {
        Locked hold(lock_);
        const EndedJob* ended = nullptr;
        for (const EndedJob& kept : work_->ended) {
            if (kept.waiting && fetchSerial_ != kept.serial && (!ended || kept.serial < ended->serial)) ended = &kept;
        }
        const bool waiting = ended || (phase_ == Phase::Fetching && fetchSerial_ != jobSerial_);
        waitForOta_ = waiting && WebServerManager::getInstance().otaExclusive();
        if (waitForOta_) return false;
        if (ended) {
            work_->fetchJob = ended->job;
            serial = ended->serial;
        } else if (phase_ == Phase::Fetching && fetchSerial_ != jobSerial_) {
            work_->fetchJob = job_;
            serial = jobSerial_;
        } else {
            return false;
        }
        fetchSerial_ = serial;
    }
    const BambuProject& project = work_->fetchJob.project;
    const bool ok = fetch_->run(project.url, project.param);

    Locked hold(lock_);
    screenDirty_ = true;
    if (!ok && (fetch_->stoppedForOta() || WebServerManager::getInstance().otaExclusive())) {
        // Not the file's fault: the same table is fetched again after the update.
        fetchSerial_ = 0;
        waitForOta_ = true;
        LogBuffer::getInstance().logPrintf("BambuManager: usage table download paused for a firmware update\n");
        return false;
    }
    for (EndedJob& ended : work_->ended) {
        if (ended.waiting && ended.serial == serial) {
            settleEndedJob(ended, ok);
            return true;
        }
    }
    if (serial != jobSerial_) return true;  // replaced, and could not be kept: logged then
    if (!ok) {
        phase_ = Phase::NoTable;
        snprintf(error_, sizeof(error_), "%s", fetch_->error());
        LogBuffer::getInstance().logPrintf("BambuManager: no usage table for this print: %s\n", error_);
        return true;
    }
    LogBuffer::getInstance().logPrintf(
        "BambuManager: usage table ready in %lu ms: %u layers, %u rows, %lu bytes fetched in %lu requests\n",
        static_cast<unsigned long>(fetch_->elapsedMs()), fetch_->counter()->layerCount(),
        static_cast<unsigned>(fetch_->rowCount()), static_cast<unsigned long>(fetch_->bytesFetched()),
        static_cast<unsigned long>(fetch_->requests()));
    tracker_.begin(fetch_->rows(), fetch_->rowCount(), project.filamentSlots, project.filamentCount, &work_->swaps);
    tableReady_ = true;
    phase_ = Phase::Tracking;
    tracker_.onLayer(layer_);
    settleIfEnded();
    return true;
}

// Caller holds lock_. The current print is still fetching its own table, so
// the tracker is free until that comes; nothing shows it meanwhile.
void BambuManager::settleEndedJob(EndedJob& ended, bool ok) {
    ended.waiting = false;
    LogBuffer& log = LogBuffer::getInstance();
    if (!ok) {
        log.logPrintf("BambuManager: no usage table for the ended print '%s': %s; its grams are not booked\n",
                      ended.job.subtaskName, fetch_->error());
        return;
    }
    log.logPrintf("BambuManager: usage table of the ended print '%s' is in, settling it\n", ended.job.subtaskName);
    const BambuProject& project = ended.job.project;
    tracker_.begin(fetch_->rows(), fetch_->rowCount(), project.filamentSlots, project.filamentCount, &ended.swaps);
    if (ended.finished) {
        tracker_.onFinished();
    } else {
        tracker_.onStopped(ended.stopLayer);
    }
    logResult(ended.job.subtaskName, ended.finished ? "finished" : "stopped", ended.layer);
    prepareBookings(ended.links, ended.shares);
}

// Caller holds lock_.
void BambuManager::settleIfEnded() {
    if (!tableReady_ || tracker_.closed()) return;
    if (finished_) {
        tracker_.onFinished();
        logResult(job_.subtaskName, "finished", layer_);
    } else if (stopped_) {
        tracker_.onStopped(stopLayer_);
        logResult(job_.subtaskName, "stopped", layer_);
    } else {
        return;
    }
    phase_ = Phase::Done;
    prepareBookings(links_, work_->shares);
}

// Caller holds lock_.
void BambuManager::logResult(const char* name, const char* how, int32_t layer) {
    LogBuffer& log = LogBuffer::getInstance();
    log.logPrintf("BambuManager: print '%s' %s at layer %ld\n", name, how, static_cast<long>(layer));
    for (size_t i = 0; i < tracker_.trayCount(); i++) {
        const BambuSlot slot = tracker_.tray(i);
        log.logPrintf("BambuManager:   AMS %u slot %u used %.2f g\n", slot.ams, slot.slot + 1,
                      static_cast<double>(tracker_.trayGrams(i)));
    }
    if (tracker_.unmappedGrams() > 0.0f) {
        log.logPrintf("BambuManager:   %.2f g from a filament with no known tray\n",
                      static_cast<double>(tracker_.unmappedGrams()));
    }
    if (tracker_.uncertainGrams() >= MIN_BOOKED_GRAMS) {
        log.logPrintf("BambuManager:   %.2f g came after more tray switches than could be kept apart: not booked\n",
                      static_cast<double>(tracker_.uncertainGrams()));
    }
}

// Caller holds lock_. tracker_ holds the settled print; links and shares say
// whose grams they are. The Spoolman calls are slow, so the download task
// makes them.
void BambuManager::prepareBookings(const BambuTrayLinks& links, const BambuSpoolShares& shares) {
    LogBuffer& log = LogBuffer::getInstance();
    bool queued = false;
    for (size_t i = 0; i < tracker_.trayCount(); i++) {
        const BambuSlot slot = tracker_.tray(i);
        const float grams = tracker_.trayGrams(i);
        if (grams < MIN_BOOKED_GRAMS) continue;
        const BambuSpool last = links.spoolFor(slot);
        const float unknown = shares.split(tracker_, slot, grams, last, [&](const BambuSpool& spool, float part) {
            if (part < MIN_BOOKED_GRAMS) return;
            if (!spool.known()) {
                log.logPrintf("BambuManager:   %.2f g of AMS %u slot %u came from a spool that was not scanned: not booked\n",
                              static_cast<double>(part), slot.ams, slot.slot + 1);
                return;
            }
            if (strcmp(spool.uid, last.uid) != 0) {
                log.logPrintf("BambuManager:   %.2f g of AMS %u slot %u go to spool %s, which was in it earlier\n",
                              static_cast<double>(part), slot.ams, slot.slot + 1, spool.uid);
            }
            if (!queueBooking(spool.uid, slot, part)) {
                log.logPrintf("BambuManager:   no room to queue %.2f g for spool %s (AMS %u slot %u): not booked\n",
                              static_cast<double>(part), spool.uid, slot.ams, slot.slot + 1);
                return;
            }
            queued = true;
            // Off the note now, in the same step that closes the print: the
            // live count stops at this moment, so the number on the screen
            // does not jump back while Spoolman is being called.
            if (notes_.use(spool.uid, part)) saveNotes_ = true;
        });
        if (unknown >= MIN_BOOKED_GRAMS) {
            log.logPrintf("BambuManager:   %.2f g of AMS %u slot %u came after more tray changes than could be kept "
                          "apart: not booked\n",
                          static_cast<double>(unknown), slot.ams, slot.slot + 1);
        }
    }
    if (queued) xTaskNotify(fetchTask_, NOTIFY_BOOK, eSetBits);
}

// Caller holds lock_. Grams for a spool already in the batch are added to it.
bool BambuManager::queueBooking(const char* uid, const BambuSlot& slot, float grams) {
    Work& work = *work_;
    for (size_t i = 0; i < work.bookingCount; i++) {
        if (strcmp(work.bookings[i].uid, uid) == 0) {
            work.bookings[i].grams += grams;
            return true;
        }
    }
    if (work.bookingCount >= MAX_BOOKINGS) return false;
    Booking& booking = work.bookings[work.bookingCount++];
    copyText(booking.uid, sizeof(booking.uid), uid);
    booking.slot = slot;
    booking.grams = grams;
    return true;
}

// Runs on the download task.
void BambuManager::runBookings() {
    Booking todo[MAX_BOOKINGS];
    size_t count;
    {
        Locked hold(lock_);
        count = work_->bookingCount;
        memcpy(todo, work_->bookings, count * sizeof(Booking));
        work_->bookingCount = 0;
    }
    retryBookings_ = false;
    LogBuffer& log = LogBuffer::getInstance();
    DeductionManager& deductions = DeductionManager::getInstance();
    for (size_t i = 0; i < count; i++) {
        const Booking& booking = todo[i];
        // Stored first: if Spoolman is down the grams wait in NVS and are
        // booked the next time this spool is scanned. If NVS refuses them,
        // they go back in the batch for the next round.
        if (!deductions.storePending(booking.uid, booking.grams)) {
            Locked hold(lock_);
            if (queueBooking(booking.uid, booking.slot, booking.grams)) {
                retryBookings_ = true;
                log.logPrintf("BambuManager: %.2f g for spool %s (AMS %u slot %u) could not be stored, trying again\n",
                              static_cast<double>(booking.grams), booking.uid, booking.slot.ams, booking.slot.slot + 1);
            } else {
                log.logPrintf("BambuManager: %.2f g for spool %s (AMS %u slot %u) could not be stored and are lost\n",
                              static_cast<double>(booking.grams), booking.uid, booking.slot.ams, booking.slot.slot + 1);
            }
            continue;
        }
        const float applied = deductions.applyViaSpoolmanIfPending(booking.uid);
        if (applied > 0.0f) {
            log.logPrintf("BambuManager: booked %.2f g on spool %s (AMS %u slot %u)\n", static_cast<double>(applied),
                          booking.uid, booking.slot.ams, booking.slot.slot + 1);
        } else {
            log.logPrintf("BambuManager: %.2f g for spool %s (AMS %u slot %u) are stored and booked later\n",
                          static_cast<double>(booking.grams), booking.uid, booking.slot.ams, booking.slot.slot + 1);
            awaitSpoolman(booking.uid);
        }
        Locked hold(lock_);
        screenDirty_ = true;
    }
}

// Runs on the download task.
void BambuManager::awaitSpoolman(const char* uid) {
    Unbooked* unbooked = work_->unbooked;
    for (size_t i = 0; i < unbookedCount_; i++) {
        if (strcmp(unbooked[i].uid, uid) == 0) {
            unbooked[i].tries = 0;
            return;
        }
    }
    if (unbookedCount_ >= MAX_BOOKINGS) return;  // still stored: the next scan books them
    if (unbookedCount_ == 0) unbookedTriedMs_ = millis();
    Unbooked& entry = unbooked[unbookedCount_++];
    copyText(entry.uid, sizeof(entry.uid), uid);
    entry.tries = 0;
}

// Runs on the download task. Offers stored grams to Spoolman again, so they
// do not wait for a scan once Spoolman is back. A spool whose grams are gone
// (booked through a scan, or here) leaves the list.
void BambuManager::retryUnbooked() {
    if (unbookedCount_ == 0 || millis() - unbookedTriedMs_ < SPOOLMAN_RETRY_MS) return;
    unbookedTriedMs_ = millis();
    if (WebServerManager::getInstance().otaExclusive()) return;
    if (!SpoolmanManager::getInstance().isConfigured()) {
        unbookedCount_ = 0;  // they wait for a scan of the spool
        return;
    }
    DeductionManager& deductions = DeductionManager::getInstance();
    Unbooked* unbooked = work_->unbooked;
    size_t kept = 0;
    for (size_t i = 0; i < unbookedCount_; i++) {
        Unbooked entry = unbooked[i];
        if (deductions.getPending(entry.uid) > 0.0f) {
            const float applied = deductions.applyViaSpoolmanIfPending(entry.uid);
            if (applied > 0.0f) {
                LogBuffer::getInstance().logPrintf("BambuManager: booked %.2f g on spool %s that waited for Spoolman\n",
                                                   static_cast<double>(applied), entry.uid);
            }
        }
        if (deductions.getPending(entry.uid) > 0.0f && ++entry.tries < SPOOLMAN_RETRY_TRIES) unbooked[kept++] = entry;
    }
    unbookedCount_ = kept;
}

size_t BambuManager::status(Snapshot& job, TrayView* out, size_t capacity, StagedView* staged) {
    memset(&job, 0, sizeof(job));
    if (staged) *staged = {};
    if (!work_) return 0;
    Locked hold(lock_);
    snapshotLocked(job);
    return trayViewsLocked(out, capacity, staged, &job.traysOmitted);
}

// Caller holds lock_.
void BambuManager::snapshotLocked(Snapshot& out) {
    out.phase = phase_;
    out.printRunningUntracked = work_->monitor.runningWithoutJob();
    snprintf(out.name, sizeof(out.name), "%s", job_.subtaskName);
    out.layer = layer_;
    out.totalLayers = work_->monitor.totalLayers();
    out.tableLayers = tableReady_ ? fetch_->counter()->layerCount() : 0;
    if (tableReady_) {
        out.trayCount = tracker_.trayCount();
        for (size_t i = 0; i < out.trayCount; i++) out.trays[i] = {tracker_.tray(i), tracker_.trayGrams(i)};
        out.unmappedGrams = tracker_.unmappedGrams();
    }
    snprintf(out.error, sizeof(out.error), "%s", error_);
}

// Caller holds lock_.
BambuScreenState::Phase BambuManager::screenPhase(bool* usageKnown) {
    *usageKnown = false;
    if (!BambuLink::getInstance().stats().connected) return BambuScreenState::Phase::Offline;
    // Ahead of the phase: it may still describe the print before this one.
    if (work_->monitor.runningWithoutJob()) return BambuScreenState::Phase::Printing;
    switch (phase_) {
        case Phase::Fetching:
            return BambuScreenState::Phase::Preparing;
        case Phase::Tracking:
            *usageKnown = true;
            return BambuScreenState::Phase::Printing;
        case Phase::NoTable:
            return finished_ || stopped_ ? BambuScreenState::Phase::Idle : BambuScreenState::Phase::Printing;
        case Phase::Done:
            *usageKnown = true;
            return finished_ ? BambuScreenState::Phase::Finished : BambuScreenState::Phase::Stopped;
        case Phase::Idle:
            break;
    }
    return BambuScreenState::Phase::Idle;
}

// Caller holds lock_. What each linked spool has supplied to the print being
// tracked so far, over every tray it was in, split as settlement splits it.
// used[k] belongs to links_.link(k).
void BambuManager::liveUse(float* used) const {
    for (size_t k = 0; k < links_.count(); k++) used[k] = 0.0f;
    if (!tableReady_ || tracker_.closed()) return;
    for (size_t i = 0; i < tracker_.trayCount(); i++) {
        const BambuSlot slot = tracker_.tray(i);
        work_->shares.split(tracker_, slot, tracker_.trayGrams(i), links_.spoolFor(slot),
                            [&](const BambuSpool& spool, float part) {
                                for (size_t k = 0; k < links_.count(); k++) {
                                    if (strcmp(links_.link(k).spool.uid, spool.uid) == 0) used[k] += part;
                                }
                            });
    }
}

// Caller holds lock_. Trays come out in unit order, then slot order. When
// there are more than capacity, the active tray is kept first, then the linked
// ones (BambuScreenLayout::keepTrays), and *omitted counts the rest.
size_t BambuManager::buildTrays(TrayView* out, size_t capacity, size_t* omitted) {
    const BambuPrintMonitor& monitor = work_->monitor;
    bool usageKnown;
    const BambuScreenState::Phase phase = screenPhase(&usageKnown);
    const bool feeding = phase == BambuScreenState::Phase::Printing || phase == BambuScreenState::Phase::Preparing;
    const BambuSlot source = feeding ? monitor.activeSource() : BambuTray::none();
    float used[BambuTrayLinks::MAX_LINKS];
    liveUse(used);

    const size_t reported = monitor.trayCount();
    uint8_t rank[BambuPrintMonitor::MAX_TRAYS];
    uint8_t keep[BambuPrintMonitor::MAX_TRAYS];
    for (size_t i = 0; i < reported; i++) {
        const BambuSlot slot = monitor.tray(i)->slot;
        rank[i] = BambuScreenLayout::trayRank(BambuTray::same(source, slot), links_.spoolFor(slot).known());
    }
    const size_t kept = BambuScreenLayout::keepTrays(rank, reported, capacity, keep);

    size_t count = 0;
    for (size_t k = 0; k < kept; k++) {
        const BambuTrayState& seen = *monitor.tray(keep[k]);
        const BambuSpool spool = links_.spoolFor(seen.slot);
        const bool active = BambuTray::same(source, seen.slot);
        TrayView view = {};
        BambuScreenTray& tray = view.tray;
        tray.ams = seen.slot.ams;
        tray.slot = seen.slot.slot;
        tray.present = seen.present;
        tray.described = seen.loaded;
        tray.hasColor = seen.hasColor;
        tray.color[0] = static_cast<uint8_t>(seen.color >> 24);
        tray.color[1] = static_cast<uint8_t>(seen.color >> 16);
        tray.color[2] = static_cast<uint8_t>(seen.color >> 8);
        snprintf(tray.type, sizeof(tray.type), "%.*s", static_cast<int>(sizeof(seen.type)), seen.type);
        tray.active = active;
        tray.gramsLeft = BambuScreenTray::GRAMS_UNKNOWN;
        view.spoolmanId = BambuTrayLinks::NO_SPOOLMAN_ID;

        if (spool.known()) {
            tray.linked = true;
            copyText(view.uid, sizeof(view.uid), spool.uid);
            view.spoolmanId = spool.spoolmanId;
            const BambuSpoolNote* note = notes_.find(spool.uid);
            if (note) {
                tray.gramsLeft = note->gramsLeft;
                // While a print runs, count down with what this spool
                // supplied so far. The note itself changes once, when
                // the print is settled.
                if (tray.gramsLeft != BambuScreenTray::GRAMS_UNKNOWN) {
                    float spoolUsed = 0.0f;
                    for (size_t j = 0; j < links_.count(); j++) {
                        if (strcmp(links_.link(j).spool.uid, spool.uid) == 0) spoolUsed = used[j];
                    }
                    const float remaining = static_cast<float>(tray.gramsLeft) - spoolUsed;
                    tray.gramsLeft = remaining <= 0.0f ? 0 : static_cast<int32_t>(remaining + 0.5f);
                }
                copyText(tray.spoolType, sizeof(tray.spoolType), note->type);
                tray.spoolHasColor = note->hasColor;
                memcpy(tray.spoolColor, note->color, sizeof(tray.spoolColor));
                // Only a tray with a spool in it can disagree with the spool.
                if (tray.present) {
                    tray.materialMismatch =
                        BambuMatch::material(note->type, tray.type) == BambuMatch::Verdict::Different;
                    tray.colorMismatch = BambuMatch::color(note->hasColor, note->color, tray.hasColor,
                                                           tray.color) == BambuMatch::Verdict::Different;
                }
            }
        }

        size_t at = count++;
        while (at > 0 && before(tray, out[at - 1].tray)) {
            out[at] = out[at - 1];
            at--;
        }
        out[at] = view;
    }
    if (omitted) *omitted = reported - kept;
    return count;
}

// Caller holds lock_.
size_t BambuManager::trayViewsLocked(TrayView* out, size_t capacity, StagedView* staged, size_t* omitted) {
    const uint32_t now = millis();
    if (staged && links_.staged(now)) {
        staged->staged = true;
        copyText(staged->uid, sizeof(staged->uid), stagedNote_.uid);
        copyText(staged->type, sizeof(staged->type), stagedNote_.type);
        const uint32_t waited = now - stagedAtMs_;
        staged->secondsLeft = waited < BambuTrayLinks::STAGE_WINDOW_MS ? (BambuTrayLinks::STAGE_WINDOW_MS - waited) / 1000 : 0;
    }
    return buildTrays(out, capacity, omitted);
}

void BambuManager::fillScreen(BambuScreenState& out) {
    out = {};
    out.activeIndex = BambuScreenState::NO_TRAY;
    screenPosted_ = false;
    if (!work_) return;
    Locked hold(lock_);
    out.phase = screenPhase(&out.usageKnown);
    out.staged = links_.staged(millis());
    if (out.staged) copyText(out.stagedType, sizeof(out.stagedType), stagedNote_.type);
    out.totalLayers = work_->monitor.totalLayers();
    // A print the scanner did not see start is not the job it followed last:
    // that job's name and layer are left out, not shown as this print's.
    if (!work_->monitor.runningWithoutJob()) {
        out.layer = layer_;
        copyText(out.job, sizeof(out.job), job_.subtaskName);
    }

    size_t omitted = 0;
    const size_t count = buildTrays(views_, BambuScreenState::MAX_TRAYS, &omitted);
    out.trayCount = static_cast<uint8_t>(count);
    out.traysOmitted = static_cast<uint8_t>(omitted);
    for (size_t i = 0; i < count; i++) {
        out.trays[i] = views_[i].tray;
        if (!out.trays[i].active) continue;
        out.activeIndex = static_cast<int8_t>(i);
        const BambuSlot slot = {out.trays[i].ams, out.trays[i].slot, true};
        if (out.usageKnown) out.activeUsedGrams = tracker_.gramsFor(slot);
    }
}

#endif // SPOOLSENSE_BAMBU
