#ifdef SPOOLSENSE_BAMBU

#include "BambuManager.h"

#include <Preferences.h>
#include <esp_heap_caps.h>
#include <new>

#include "ApplicationManager.h"
#include "BambuJobFetch.h"
#include "BambuLink.h"
#include "BambuMatch.h"
#include "DeductionManager.h"
#include "LogBuffer.h"
#include "TaskUtils.h"

struct BambuManager::Work {
    BambuReportParser parser;
    BambuReport report;
    BambuPrintMonitor monitor;
    BambuJob fetchJob;  // the download task's own copy of the job it is fetching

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

}  // namespace

BambuManager& BambuManager::getInstance() {
    static BambuManager instance;
    return instance;
}

bool BambuManager::begin() {
    if (work_) return true;
    lock_ = xSemaphoreCreateRecursiveMutex();
    saveLock_ = xSemaphoreCreateMutex();
    void* workMem = psramAlloc(sizeof(Work));
    void* fetchMem = psramAlloc(sizeof(BambuJobFetch));
    if (!lock_ || !saveLock_ || !workMem || !fetchMem) {
        LogBuffer::getInstance().logPrintf("BambuManager: no memory, print tracking is off\n");
        if (workMem) heap_caps_free(workMem);
        if (fetchMem) heap_caps_free(fetchMem);
        return false;
    }
    fetch_ = new (fetchMem) BambuJobFetch();
    if (!fetch_->begin()) {
        LogBuffer::getInstance().logPrintf("BambuManager: %s\n", fetch_->error());
        heap_caps_free(workMem);
        return false;
    }
    loadLinks();

    const BaseType_t rc =
        createTaskWithAffinity(fetchTaskEntry, "BambuFetch", FETCH_TASK_STACK, this, 1, &fetchTask_, 1);
    if (!taskCreationSucceeded(rc, &fetchTask_)) {
        LogBuffer::getInstance().logPrintf("BambuManager: download task not started (rc=%ld)\n",
                                           static_cast<long>(rc));
        fetchTask_ = nullptr;
        heap_caps_free(workMem);
        return false;
    }
    // Last: work_ is what tells the other tasks the manager is running.
    work_ = new (workMem) Work(onPrintEvent, this);
    BambuLink::getInstance().setHandler(onLinkMessage, this);
    BambuLink::getInstance().setStateHandler(onLinkState, this);
    return true;
}

void BambuManager::loadLinks() {
    Preferences prefs;
    if (!prefs.begin(NVS_NAMESPACE, true)) return;  // nothing was ever saved
    uint8_t blob[BambuSpoolNotes::MAX_BLOB_SIZE];
    static_assert(sizeof(blob) >= BambuTrayLinks::MAX_BLOB_SIZE, "one buffer serves both tables");
    size_t size = prefs.getBytes(NVS_LINKS, blob, sizeof(blob));
    if (size > 0 && !links_.load(blob, size)) {
        LogBuffer::getInstance().logPrintf("BambuManager: stored tray links were not readable, starting empty\n");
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
    uint8_t linkBlob[BambuTrayLinks::MAX_BLOB_SIZE];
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
        if (links) linkSize = links_.save(linkBlob, sizeof(linkBlob));
        if (notes) noteSize = notes_.save(noteBlob, sizeof(noteBlob));
    }
    if (links || notes) {
        Preferences prefs;
        bool ok = prefs.begin(NVS_NAMESPACE, false);
        if (ok && links) ok = prefs.putBytes(NVS_LINKS, linkBlob, linkSize) == linkSize;
        if (ok && notes) ok = prefs.putBytes(NVS_NOTES, noteBlob, noteSize) == noteSize;
        prefs.end();
        if (!ok) LogBuffer::getInstance().logPrintf("BambuManager: tray links could not be saved\n");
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
    if (!ApplicationManager::getInstance().sendMessage(msg)) screenPosted_ = false;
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

// Caller holds lock_.
void BambuManager::afterReport() {
    const BambuPrintMonitor& monitor = work_->monitor;
    if (!reported_) {
        reported_ = true;
        screenDirty_ = true;
    }
    if (!reconciled_ && monitor.trayCount() > 0) {
        // The links were stored before this boot. A tray the printer now shows
        // empty lost its spool while the scanner was off.
        reconciled_ = true;
        bool changed = false;
        for (size_t i = 0; i < monitor.trayCount(); i++) {
            const BambuTrayState* tray = monitor.tray(i);
            if (links_.reconcile(tray->slot, tray->present)) changed = true;
        }
        if (changed) {
            LogBuffer::getInstance().logPrintf("BambuManager: dropped links of trays that are empty now\n");
            linksChanged();
        }
        screenDirty_ = true;
    }
    if (links_.expireStaging(millis())) {
        LogBuffer::getInstance().logPrintf("BambuManager: scanned spool %s was not put in a tray in time\n",
                                           stagedNote_.uid);
        stagedNote_ = {};
        screenDirty_ = true;
    }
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
            if (links_.onTrayEmptied(event.slot, millis())) linksChanged();
            break;
        case BambuPrintEventType::ActiveSourceChanged:
            if (event.slot.valid) {
                log.logPrintf("BambuManager: printer now feeds from AMS %u slot %u\n", event.slot.ams,
                              event.slot.slot + 1);
                loadedOutsidePrint(event.slot);
            }
            break;
    }
}

// Caller holds lock_.
void BambuManager::trayFilled(const BambuSlot& slot) {
    LogBuffer& log = LogBuffer::getInstance();
    const BambuFillResult result = links_.onTrayFilled(slot, millis());
    switch (result.outcome) {
        case BambuFillOutcome::Linked: {
            const BambuSpool spool = links_.spoolFor(slot);
            if (strcmp(spool.uid, stagedNote_.uid) == 0) {
                notes_.set(spool.uid, stagedNote_.type, stagedNote_.gramsLeft,
                           stagedNote_.hasColor ? stagedNote_.color : nullptr);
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
    if (!links_.staged(millis())) return;
    bool usageKnown;
    const BambuScreenState::Phase phase = screenPhase(&usageKnown);
    if (phase == BambuScreenState::Phase::Printing || phase == BambuScreenState::Phase::Preparing) return;
    LogBuffer::getInstance().logPrintf("BambuManager: filament loaded from AMS %u slot %u with a scan waiting\n",
                                       slot.ams, slot.slot + 1);
    trayFilled(slot);
}

// Caller holds lock_.
void BambuManager::linksChanged() {
    // A spool that is out of its tray keeps its note while it may come back.
    const uint32_t now = millis();
    notes_.prune([this, now](const char* uid) { return links_.holds(uid, now); });
    saveLinks_ = saveNotes_ = true;
    screenDirty_ = true;
}

void BambuManager::onSpoolScanned(const char* uid, int32_t spoolmanId, const char* type, int32_t gramsLeft,
                                  const uint8_t* rgb) {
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
            if (gramsLeft >= 0) stagedNote_.gramsLeft = gramsLeft;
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
            if (known->type[0] == '\0' && type && type[0] != '\0') {
                changed = notes_.set(id, type, known->gramsLeft);
            }
            if (gramsLeft >= 0 && notes_.setGrams(id, gramsLeft)) changed = true;
            if (rgb && !notes_.find(id)->hasColor && notes_.setColor(id, rgb)) changed = true;
            if (changed) saveNotes_ = screenDirty_ = true;
        }
    }
    publishChanges();
}

// Caller holds lock_.
void BambuManager::startJob(const BambuJob& job) {
    job_ = job;
    jobSerial_++;
    phase_ = Phase::Fetching;
    tableReady_ = false;
    finished_ = stopped_ = false;
    stopLayer_ = layer_ = 0;
    error_[0] = '\0';
    LogBuffer::getInstance().logPrintf("BambuManager: print '%s' started, %u filaments, fetching %s\n",
                                       job.subtaskName, job.project.filamentCount, job.project.param);
    xTaskNotify(fetchTask_, NOTIFY_FETCH, eSetBits);
}

void BambuManager::fetchTaskEntry(void* self) {
    static_cast<BambuManager*>(self)->fetchLoop();
}

void BambuManager::fetchLoop() {
    for (;;) {
        uint32_t bits = 0;
        xTaskNotifyWait(0, UINT32_MAX, &bits, portMAX_DELAY);
        if (bits & NOTIFY_FETCH) runFetch();
        // Also after a download: a print that ended while its file was still
        // being read is settled by runFetch itself.
        runBookings();
        publishChanges();
    }
}

void BambuManager::runFetch() {
    uint32_t serial;
    {
        Locked hold(lock_);
        work_->fetchJob = job_;
        serial = jobSerial_;
    }
    const BambuProject& project = work_->fetchJob.project;
    const bool ok = fetch_->run(project.url, project.param);

    Locked hold(lock_);
    if (serial != jobSerial_) return;  // a newer print started meanwhile; its notify is pending
    screenDirty_ = true;
    if (!ok) {
        phase_ = Phase::NoTable;
        snprintf(error_, sizeof(error_), "%s", fetch_->error());
        LogBuffer::getInstance().logPrintf("BambuManager: no usage table for this print: %s\n", error_);
        return;
    }
    LogBuffer::getInstance().logPrintf(
        "BambuManager: usage table ready in %lu ms: %u layers, %u rows, %lu bytes fetched in %lu requests\n",
        static_cast<unsigned long>(fetch_->elapsedMs()), fetch_->counter()->layerCount(),
        static_cast<unsigned>(fetch_->rowCount()), static_cast<unsigned long>(fetch_->bytesFetched()),
        static_cast<unsigned long>(fetch_->requests()));
    tracker_.begin(fetch_->rows(), fetch_->rowCount(), project.filamentSlots, project.filamentCount);
    tableReady_ = true;
    phase_ = Phase::Tracking;
    tracker_.onLayer(layer_);
    settleIfEnded();
}

// Caller holds lock_.
void BambuManager::settleIfEnded() {
    if (!tableReady_ || tracker_.closed()) return;
    if (finished_) {
        tracker_.onFinished();
        logResult("finished");
    } else if (stopped_) {
        tracker_.onStopped(stopLayer_);
        logResult("stopped");
    } else {
        return;
    }
    phase_ = Phase::Done;
    prepareBookings();
}

// Caller holds lock_.
void BambuManager::logResult(const char* how) {
    LogBuffer& log = LogBuffer::getInstance();
    log.logPrintf("BambuManager: print '%s' %s at layer %ld\n", job_.subtaskName, how, static_cast<long>(layer_));
    for (size_t i = 0; i < tracker_.trayCount(); i++) {
        const BambuSlot slot = tracker_.tray(i);
        log.logPrintf("BambuManager:   AMS %u slot %u used %.2f g\n", slot.ams, slot.slot + 1,
                      static_cast<double>(tracker_.trayGrams(i)));
    }
    if (tracker_.unmappedGrams() > 0.0f) {
        log.logPrintf("BambuManager:   %.2f g from a filament with no known tray\n",
                      static_cast<double>(tracker_.unmappedGrams()));
    }
}

// Caller holds lock_. The Spoolman calls are slow, so the download task makes them.
void BambuManager::prepareBookings() {
    LogBuffer& log = LogBuffer::getInstance();
    bookingCount_ = 0;
    for (size_t i = 0; i < tracker_.trayCount(); i++) {
        const BambuSlot slot = tracker_.tray(i);
        const float grams = tracker_.trayGrams(i);
        if (grams < MIN_BOOKED_GRAMS) continue;
        const BambuSpool spool = links_.spoolFor(slot);
        if (!spool.known()) {
            log.logPrintf("BambuManager:   no spool was scanned for AMS %u slot %u: its %.2f g are not booked\n",
                          slot.ams, slot.slot + 1, static_cast<double>(grams));
            continue;
        }
        Booking& booking = bookings_[bookingCount_++];
        copyText(booking.uid, sizeof(booking.uid), spool.uid);
        booking.slot = slot;
        booking.grams = grams;
        // Off the note now, in the same step that closes the print: the live
        // count below stops at this moment, so the number on the screen does
        // not jump back while Spoolman is being called.
        if (notes_.use(spool.uid, grams)) saveNotes_ = true;
    }
    if (bookingCount_ > 0) xTaskNotify(fetchTask_, NOTIFY_BOOK, eSetBits);
}

// Runs on the download task.
void BambuManager::runBookings() {
    Booking todo[BambuUsageTracker::MAX_TRAYS];
    size_t count;
    {
        Locked hold(lock_);
        count = bookingCount_;
        memcpy(todo, bookings_, count * sizeof(Booking));
        bookingCount_ = 0;
    }
    LogBuffer& log = LogBuffer::getInstance();
    DeductionManager& deductions = DeductionManager::getInstance();
    for (size_t i = 0; i < count; i++) {
        const Booking& booking = todo[i];
        // Stored first: if Spoolman is down the grams wait in NVS and are
        // booked the next time this spool is scanned.
        deductions.storePending(booking.uid, booking.grams);
        const float applied = deductions.applyViaSpoolmanIfPending(booking.uid);
        if (applied > 0.0f) {
            log.logPrintf("BambuManager: booked %.2f g on spool %s (AMS %u slot %u)\n", static_cast<double>(applied),
                          booking.uid, booking.slot.ams, booking.slot.slot + 1);
        } else {
            log.logPrintf("BambuManager: %.2f g for spool %s (AMS %u slot %u) are stored and booked later\n",
                          static_cast<double>(booking.grams), booking.uid, booking.slot.ams, booking.slot.slot + 1);
        }
        Locked hold(lock_);
        screenDirty_ = true;
    }
}

void BambuManager::snapshot(Snapshot& out) {
    memset(&out, 0, sizeof(out));
    if (!work_) return;
    Locked hold(lock_);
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
            return BambuScreenState::Phase::Finished;
        case Phase::Idle:
            break;
    }
    return work_->monitor.runningWithoutJob() ? BambuScreenState::Phase::Printing : BambuScreenState::Phase::Idle;
}

// Caller holds lock_. Trays come out in unit order, then slot order.
size_t BambuManager::buildTrays(TrayView* out, size_t capacity) {
    const BambuPrintMonitor& monitor = work_->monitor;
    bool usageKnown;
    const BambuScreenState::Phase phase = screenPhase(&usageKnown);
    const bool feeding = phase == BambuScreenState::Phase::Printing || phase == BambuScreenState::Phase::Preparing;
    const BambuSlot source = feeding ? monitor.activeSource() : BambuTray::none();

    size_t count = 0;
    for (size_t i = 0; i < monitor.trayCount() && count < capacity; i++) {
        const BambuTrayState& seen = *monitor.tray(i);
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
        tray.active = source.valid && source.ams == seen.slot.ams && source.slot == seen.slot.slot;
        tray.gramsLeft = BambuScreenTray::GRAMS_UNKNOWN;
        view.spoolmanId = BambuTrayLinks::NO_SPOOLMAN_ID;

        const BambuSpool spool = links_.spoolFor(seen.slot);
        if (spool.known()) {
            tray.linked = true;
            copyText(view.uid, sizeof(view.uid), spool.uid);
            view.spoolmanId = spool.spoolmanId;
            const BambuSpoolNote* note = notes_.find(spool.uid);
            if (note) {
                tray.gramsLeft = note->gramsLeft;
                // While a print runs, count down with it: the grams this tray
                // used so far, updated at every new layer. The note itself
                // changes once, when the print is settled.
                if (tray.gramsLeft != BambuScreenTray::GRAMS_UNKNOWN && tableReady_ && !tracker_.closed()) {
                    const float left = static_cast<float>(tray.gramsLeft) - tracker_.gramsFor(seen.slot);
                    tray.gramsLeft = left <= 0.0f ? 0 : static_cast<int32_t>(left + 0.5f);
                }
                copyText(tray.spoolType, sizeof(tray.spoolType), note->type);
                tray.spoolHasColor = note->hasColor;
                memcpy(tray.spoolColor, note->color, sizeof(tray.spoolColor));
                // Only a tray with a spool in it can disagree with the spool.
                if (tray.present) {
                    tray.materialMismatch = BambuMatch::material(note->type, tray.type) == BambuMatch::Verdict::Different;
                    tray.colorMismatch = BambuMatch::color(note->hasColor, note->color, tray.hasColor, tray.color) ==
                                         BambuMatch::Verdict::Different;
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
    return count;
}

size_t BambuManager::trayViews(TrayView* out, size_t capacity, StagedView* staged) {
    if (staged) *staged = {};
    if (!work_) return 0;
    Locked hold(lock_);
    const uint32_t now = millis();
    if (staged && links_.staged(now)) {
        staged->staged = true;
        copyText(staged->uid, sizeof(staged->uid), stagedNote_.uid);
        copyText(staged->type, sizeof(staged->type), stagedNote_.type);
        const uint32_t waited = now - stagedAtMs_;
        staged->secondsLeft = waited < BambuTrayLinks::STAGE_WINDOW_MS ? (BambuTrayLinks::STAGE_WINDOW_MS - waited) / 1000 : 0;
    }
    return buildTrays(out, capacity);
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
    out.layer = layer_;
    out.totalLayers = work_->monitor.totalLayers();
    copyText(out.job, sizeof(out.job), job_.subtaskName);

    const size_t count = buildTrays(views_, BambuScreenState::MAX_TRAYS);
    out.trayCount = static_cast<uint8_t>(count);
    for (size_t i = 0; i < count; i++) {
        out.trays[i] = views_[i].tray;
        if (!out.trays[i].active) continue;
        out.activeIndex = static_cast<int8_t>(i);
        const BambuSlot slot = {out.trays[i].ams, out.trays[i].slot, true};
        if (tableReady_) out.activeUsedGrams = tracker_.gramsFor(slot);
    }
}

#endif // SPOOLSENSE_BAMBU
