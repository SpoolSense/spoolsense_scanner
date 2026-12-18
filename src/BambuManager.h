#ifndef BAMBU_MANAGER_H
#define BAMBU_MANAGER_H

#ifdef SPOOLSENSE_BAMBU

#include <Arduino.h>
#include <atomic>

#include "BambuFeedSwaps.h"
#include "BambuLinkStore.h"
#include "BambuPrintMonitor.h"
#include "BambuReport.h"
#include "BambuScreenTypes.h"
#include "BambuSpoolNotes.h"
#include "BambuSpoolShares.h"
#include "BambuTrayLinks.h"
#include "BambuUsageTracker.h"

class BambuJobFetch;

// BambuManager — follows a print on a Bambu printer, works out how many grams
// each tray used, and books them on the spools that were scanned into those
// trays (issue #389).
//
// The printer link hands every status report to the manager on the link's
// task. A print-start report starts a download of the print file on a task of
// its own (it takes tens of seconds); the grams-per-layer table it yields is
// then walked as the printer reports each new layer. A print that ends or is
// stopped before the table is ready is settled as soon as the table arrives,
// also when the next print has started by then: two such ended prints are kept
// with the tray links they need, and their tables are fetched, oldest first,
// before the new one's. A third is logged and its grams are not booked.
//
// A scanner that boots while a print is already running never saw the print
// start, so it has no file link and does not track that print.
//
// A spool gets its tray like this: it is scanned, and within five minutes
// the next tray the printer reports a spool going into, or the next tray it
// loads filament from while not printing, is its tray (the AMS 3P reports no
// spool going in). The link holds until the printer reports that tray empty.
// When a print is settled, each tray's grams go to DeductionManager for the
// spool that supplied them (BambuSpoolShares: a tray's link may change during
// a print; BambuFeedSwaps: the AMS may go on from a backup tray); grams of a
// tray with no linked spool are only logged. A booking NVS did not take stays
// queued and is tried again; one Spoolman did not take waits in NVS and is
// offered to Spoolman again every minute for an hour, and on the next scan of
// the spool.

class BambuManager {
public:
    enum class Phase : uint8_t { Idle, Fetching, Tracking, NoTable, Done };

    struct TrayUse {
        BambuSlot slot;
        float grams;
    };

    struct Snapshot {
        Phase phase;
        bool printRunningUntracked;  // a print was already running at boot
        char name[BambuReport::SUBTASK_NAME_MAX];
        int32_t layer;
        int32_t totalLayers;
        uint16_t tableLayers;
        size_t trayCount;
        TrayUse trays[BambuUsageTracker::MAX_TRAYS];
        float unmappedGrams;
        char error[128];
        size_t traysOmitted;  // reported trays left out of the tray list for lack of room
    };

    // One tray as the printer reports it, with the spool linked to it.
    struct TrayView {
        BambuScreenTray tray;
        char uid[BambuSpoolNote::UID_MAX + 1];  // empty when no spool is linked
        int32_t spoolmanId;
    };

    struct StagedView {
        bool staged;
        char uid[BambuSpoolNote::UID_MAX + 1];
        char type[BambuSpoolNote::TYPE_MAX];
        uint32_t secondsLeft;
    };

    static BambuManager& getInstance();

    // Allocates the working memory in PSRAM, loads the tray links saved for
    // this printer, hooks into the printer link and starts the download task.
    // Call before the link's task starts.
    bool begin(const char* printerSerial);
    // begin() failed this boot: prints are not followed.
    bool startFailed() const { return startFailed_; }

    // The print and every tray with its linked spool, for the web page, read
    // together so they describe the same moment. Returns the tray count.
    size_t status(Snapshot& job, TrayView* out, size_t capacity, StagedView* staged);

    // A spool was scanned: the next tray that gets a spool is its tray. type
    // may be empty, gramsLeft negative and rgb null when the tag does not say.
    // gramsNominal: gramsLeft is the spool's size as the tag states it, not a
    // weight; it never replaces grams this scanner already tracks for it.
    void onSpoolScanned(const char* uid, int32_t spoolmanId, const char* type, int32_t gramsLeft,
                        const uint8_t* rgb, bool gramsNominal = false);
    // Spoolman answered for a spool: fresher grams, and a type and colour if
    // none is known. rgb may be null.
    void onSpoolInfo(const char* uid, const char* type, int32_t gramsLeft, const uint8_t* rgb);

    // What the screen shows. Also clears the "screen is stale" notice, so the
    // next change posts a new BAMBU_SCREEN message.
    void fillScreen(BambuScreenState& out);
    // Asks for the printer view to be drawn again, after something else took
    // the screen. Does nothing until the printer has reported once.
    void refreshScreen();
    // Drops a scan whose five minutes ran out, so the screen stops asking for
    // a tray also when the printer sends nothing, and posts a redraw that
    // found the app queue full. Cheap; call now and then.
    void expireStaging();

private:
    static constexpr uint32_t FETCH_TASK_STACK = 12288;  // a TLS handshake runs on it
    static constexpr uint32_t NOTIFY_FETCH = 1u << 0;
    static constexpr uint32_t NOTIFY_BOOK = 1u << 1;
    // Below this a tray was only primed or wiped on: not worth a Spoolman call.
    static constexpr float MIN_BOOKED_GRAMS = 0.05f;
    // Two prints' worth: a tray whose spool changed books more than once, and
    // an ended print can be settled while earlier bookings still wait.
    static constexpr size_t MAX_BOOKINGS = 2 * BambuUsageTracker::MAX_TRAYS;
    static constexpr uint32_t BOOKING_RETRY_MS = 60000;
    // Prints that ended before their table arrived, kept to be settled later.
    static constexpr size_t MAX_ENDED = 2;
    // Grams stored for a spool Spoolman did not take are offered again this
    // often, this many times; after that the next scan of the spool books them.
    static constexpr uint32_t SPOOLMAN_RETRY_MS = 60000;
    static constexpr uint8_t SPOOLMAN_RETRY_TRIES = 60;
    static constexpr uint32_t OTA_POLL_MS = 5000;
    static constexpr uint32_t SAVE_FAIL_LOG_MS = 60000;

    struct Work;  // parser, report, monitor, ended prints, bookings: about 18 KB, kept in PSRAM
    struct EndedJob;

    struct Booking {
        char uid[BambuSpoolNote::UID_MAX + 1];
        BambuSlot slot;
        float grams;
    };

    struct Unbooked {
        char uid[BambuSpoolNote::UID_MAX + 1];
        uint8_t tries;
    };

    BambuManager() = default;
    BambuManager(const BambuManager&) = delete;
    BambuManager& operator=(const BambuManager&) = delete;

    static void onLinkMessage(const uint8_t* payload, size_t len, void* self);
    static void onLinkState(bool connected, void* self);
    static void onPrintEvent(void* self, const BambuPrintEvent& event);
    static void fetchTaskEntry(void* self);

    bool abandonBegin(void* workMem, void* fetchMem);
    void handleEvent(const BambuPrintEvent& event);
    void startJob(const BambuJob& job);
    void keepEndedJob();
    void fetchLoop();
    bool fetchNext();
    void settleEndedJob(EndedJob& ended, bool ok);
    void runBookings();
    void awaitSpoolman(const char* uid);
    void retryUnbooked();
    void settleIfEnded();
    void logResult(const char* name, const char* how, int32_t layer);
    void prepareBookings(const BambuTrayLinks& links, const BambuSpoolShares& shares);
    bool queueBooking(const char* uid, const BambuSlot& slot, float grams);
    void afterReport();
    bool expireStagingLocked(uint32_t now);
    bool reportEndsPrint() const;
    void liveUse(float* used) const;
    void trayFilled(const BambuSlot& slot);
    void loadedOutsidePrint(const BambuSlot& slot);
    void feedChanged(const BambuPrintEvent& event);
    bool following() const;
    bool printerBusy() const;
    void linksChanging();
    void linksChanged();
    void loadLinks();
    void flushSaves();
    void publishChanges();
    void snapshotLocked(Snapshot& out);
    size_t trayViewsLocked(TrayView* out, size_t capacity, StagedView* staged, size_t* omitted);
    BambuScreenState::Phase screenPhase(bool* usageKnown);
    size_t buildTrays(TrayView* out, size_t capacity, size_t* omitted);

    Work* work_ = nullptr;
    BambuJobFetch* fetch_ = nullptr;
    BambuUsageTracker tracker_;
    SemaphoreHandle_t lock_ = nullptr;      // recursive: print events arrive while a report is applied
    SemaphoreHandle_t saveLock_ = nullptr;  // keeps two NVS saves in order; taken before lock_, never after
    TaskHandle_t fetchTask_ = nullptr;

    // Guarded by lock_: written on the link task, read by the download task,
    // the app task and the web server.
    Phase phase_ = Phase::Idle;
    uint32_t jobSerial_ = 0;
    uint32_t fetchSerial_ = 0;  // the job whose table was fetched last, or is being fetched
    BambuJob job_ = {};
    bool tableReady_ = false;
    bool finished_ = false;
    bool stopped_ = false;
    int32_t stopLayer_ = 0;
    int32_t layer_ = 0;
    char error_[128] = {};

    BambuTrayLinks links_;
    BambuSpoolNotes notes_;
    BambuSpoolNote stagedNote_ = {};  // what the scan said about the staged spool
    bool stagedGramsNominal_ = false;  // stagedNote_.gramsLeft is the tag's nominal size
    uint32_t stagedAtMs_ = 0;
    bool reported_ = false;    // the printer has sent at least one report
    bool untrackedShown_ = false;  // runningWithoutJob() as the screen last saw it
    BambuSlot sourceShown_ = BambuTray::none();  // the active source the last screen update saw
    bool saveLinks_ = false;
    bool saveNotes_ = false;
    bool screenDirty_ = false;
    TrayView views_[BambuScreenState::MAX_TRAYS] = {};  // scratch for fillScreen

    char printerSerial_[BambuLinkStore::SERIAL_MAX + 1] = {};  // set in begin(), read-only after
    bool retryBookings_ = false;  // download task only: a booking waits for NVS
    size_t unbookedCount_ = 0;     // download task only: entries of Work::unbooked
    uint32_t unbookedTriedMs_ = 0;
    bool waitForOta_ = false;     // download task only: a table waits for a firmware update to end
    uint32_t saveFailLoggedMs_ = 0;  // under saveLock_
    bool saveFailLogged_ = false;    // under saveLock_

    std::atomic<bool> screenPosted_{false};  // a BAMBU_SCREEN message is on its way
    std::atomic<bool> startFailed_{false};
};

#endif // SPOOLSENSE_BAMBU
#endif // BAMBU_MANAGER_H
