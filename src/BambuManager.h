#ifndef BAMBU_MANAGER_H
#define BAMBU_MANAGER_H

#ifdef SPOOLSENSE_BAMBU

#include <Arduino.h>
#include <atomic>

#include "BambuPrintMonitor.h"
#include "BambuReport.h"
#include "BambuScreenTypes.h"
#include "BambuSpoolNotes.h"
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
// stopped before the table is ready is settled as soon as the table arrives.
//
// A scanner that boots while a print is already running never saw the print
// start, so it has no file link and does not track that print.
//
// A spool gets its tray like this: it is scanned, and within five minutes
// the next tray the printer reports a spool going into, or the next tray it
// loads filament from while not printing, is its tray (the AMS 3P reports no
// spool going in). The link holds until the printer reports that tray empty. When a print is
// settled, each tray's grams go to DeductionManager for the linked spool;
// grams of a tray with no linked spool are only logged.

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

    // Allocates the working memory in PSRAM, loads the tray links, hooks into
    // the printer link and starts the download task. Call before the link's
    // task starts.
    bool begin();

    void snapshot(Snapshot& out);

    // A spool was scanned: the next tray that gets a spool is its tray. type
    // may be empty, gramsLeft negative and rgb null when the tag does not say.
    void onSpoolScanned(const char* uid, int32_t spoolmanId, const char* type, int32_t gramsLeft,
                        const uint8_t* rgb);
    // Spoolman answered for a spool: fresher grams, and a type and colour if
    // none is known. rgb may be null.
    void onSpoolInfo(const char* uid, const char* type, int32_t gramsLeft, const uint8_t* rgb);

    // What the screen shows. Also clears the "screen is stale" notice, so the
    // next change posts a new BAMBU_SCREEN message.
    void fillScreen(BambuScreenState& out);
    // Asks for the printer view to be drawn again, after something else took
    // the screen. Does nothing until the printer has reported once.
    void refreshScreen();
    // Every tray with its linked spool, for the web page. Returns the count.
    size_t trayViews(TrayView* out, size_t capacity, StagedView* staged);

private:
    static constexpr uint32_t FETCH_TASK_STACK = 12288;  // a TLS handshake runs on it
    static constexpr uint32_t NOTIFY_FETCH = 1u << 0;
    static constexpr uint32_t NOTIFY_BOOK = 1u << 1;
    // Below this a tray was only primed or wiped on: not worth a Spoolman call.
    static constexpr float MIN_BOOKED_GRAMS = 0.05f;

    struct Work;  // parser, report, monitor: about 8 KB, kept in PSRAM

    struct Booking {
        char uid[BambuSpoolNote::UID_MAX + 1];
        BambuSlot slot;
        float grams;
    };

    BambuManager() = default;
    BambuManager(const BambuManager&) = delete;
    BambuManager& operator=(const BambuManager&) = delete;

    static void onLinkMessage(const uint8_t* payload, size_t len, void* self);
    static void onLinkState(bool connected, void* self);
    static void onPrintEvent(void* self, const BambuPrintEvent& event);
    static void fetchTaskEntry(void* self);

    void handleEvent(const BambuPrintEvent& event);
    void startJob(const BambuJob& job);
    void fetchLoop();
    void runFetch();
    void runBookings();
    void settleIfEnded();
    void logResult(const char* how);
    void prepareBookings();
    void afterReport();
    void trayFilled(const BambuSlot& slot);
    void loadedOutsidePrint(const BambuSlot& slot);
    void linksChanged();
    void loadLinks();
    void flushSaves();
    void publishChanges();
    BambuScreenState::Phase screenPhase(bool* usageKnown);
    size_t buildTrays(TrayView* out, size_t capacity);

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
    uint32_t stagedAtMs_ = 0;
    bool reported_ = false;    // the printer has sent at least one report
    bool reconciled_ = false;  // the stored links were checked against the printer's first report
    bool saveLinks_ = false;
    bool saveNotes_ = false;
    bool screenDirty_ = false;
    Booking bookings_[BambuUsageTracker::MAX_TRAYS] = {};
    size_t bookingCount_ = 0;
    TrayView views_[BambuScreenState::MAX_TRAYS] = {};  // scratch for fillScreen

    std::atomic<bool> screenPosted_{false};  // a BAMBU_SCREEN message is on its way
};

#endif // SPOOLSENSE_BAMBU
#endif // BAMBU_MANAGER_H
