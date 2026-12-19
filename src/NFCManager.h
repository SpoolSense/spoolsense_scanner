#ifndef NFC_MANAGER_H
#define NFC_MANAGER_H

#ifdef NATIVE_TEST
  #include "platform/NativePlatform.h"
#else
  #include <freertos/FreeRTOS.h>
  #include <freertos/queue.h>
  #include <freertos/semphr.h>
  #include <esp_task_wdt.h>
#endif
#include <atomic>
#include "NFCTypes.h"
#include "NFCConnectionI.h"
#include "TigerTagParser.h"
#include "OpenSpoolParser.h"
#include "opentag3d_lib.h"
#include "BambuTagParser.h"
#include "RawWriteSlot.h"
#include "RequestId.h"
#include <atomic>

// Sidecar for WRITE_ATOMIC: filled by HTTP handler, consumed by scan task.
// All fields are optional — only those with has_* = true are applied.
struct AtomicWriteFields {
    bool has_material_type = false;
    uint8_t material_type = 0;
    bool has_color = false;
    uint8_t color[4] = {0};
    bool has_initial_weight = false;
    float initial_weight_g = 0;
    bool has_consumed_weight = false;
    float consumed_weight = 0;
    bool has_brand_name = false;
    char brand_name[33] = {0};
    bool has_spoolman_id = false;
    int32_t spoolman_id = 0;
    bool has_density = false;
    float density = 0;
    bool has_diameter = false;
    float diameter_mm = 0;
    bool has_material_name = false;
    char material_name[33] = {0};
    bool has_min_print_temp = false;
    int16_t min_print_temp = 0;
    bool has_max_print_temp = false;
    int16_t max_print_temp = 0;
    bool has_preheat_temp = false;
    int16_t preheat_temp = 0;
    bool has_min_bed_temp = false;
    int16_t min_bed_temp = 0;
    bool has_max_bed_temp = false;
    int16_t max_bed_temp = 0;
    volatile bool pending = false;
};

struct GenericTagSpoolInfo {
    char material_type[32];
    char manufacturer[64];
    char color_hex[8];
    float remaining_weight_g;
    int32_t spoolman_id;
    int16_t extruder_temp;
    int16_t bed_temp;
    bool valid;
};

class NFCManager {
public:
    static NFCManager& getInstance();
    bool begin();                                    // Init hardware + queues
    bool startScanTask();                            // Start FreeRTOS scan task; true only if the task is live
    bool enqueueWrite(const NFCWriteRequest& req);   // Queue a write request
    bool enqueueRawWrite(const NFCWriteRequest& req, const uint8_t* data, size_t dataSize);
    bool enqueueOpenTag3DPatch(const NFCWriteRequest& req, const opentag3d_patch_t& patch);
    void setAtomicWriteFields(const AtomicWriteFields& fields) { atomicWriteFields_ = fields; }
    bool writeSpoolmanDataToTag(int32_t spoolman_id, const char* expected_spool_id = nullptr);
    bool isRequestCompleted(uint32_t request_id);    // Check if request done
    uint32_t generateRequestId();                    // Monotonic request ID
    void requestCurrentSpool();                      // Clear dedup to resend current spool
    bool scanOnce();                                 // Single scan cycle (for testing)
    bool getCurrentSpoolState(CurrentSpoolState& out);
    bool getLastTigerTagData(TigerTagData& out);
    bool getLastOpenTag3DData(opentag3d_t& out);
    bool getLastOpenSpoolData(OpenSpoolData& out);
    bool getLastBambuTagData(BambuTagData& out);
    // Returns reader identification string (e.g. "PN5180 v3.4", "PN532 v1.6")
    bool getNfcReaderInfo(char* buf, size_t len) const;
    void pauseScanTask();
    void resumeScanTask();
    bool isWriteQueueEmpty() const;
    // Outcome of the most recent write request, for the web writer pages.
    // Returns false if no write has finished yet.
    bool getLastWriteResult(uint32_t& requestId, bool& ok, char* error, size_t errorLen);
    // Result of one write by request ID. Expired: it finished (it is among the
    // completed requests), but its result is no longer kept.
    enum class WriteResultState : uint8_t { Pending, Done, Expired };
    WriteResultState getWriteResult(uint32_t requestId, bool& ok, char* error, size_t errorLen);
    static constexpr uint8_t WRITE_QUEUE_LEN = 8;

    // Cooperative diagnostic pause for the self-test wizard (#253). Unlike
    // pauseScanTask()/vTaskSuspend, the scan task only stops at its safe loop
    // boundary (no SPI transaction in flight), so the wizard can take exclusive
    // ownership of the reader. Usage: requestScanPause(); waitForScanPaused();
    // ... drive getDiagConnection() ...; resumeScan();
    // Counted: the scan stays paused until every caller that asked has
    // resumed, so one holder cannot release another's pause.
    void requestScanPause() { pauseHolders_.fetch_add(1); }
    void resumeScan() {
        uint8_t held = pauseHolders_.load();
        while (held > 0 && !pauseHolders_.compare_exchange_weak(held, held - 1)) {}
    }
    bool isScanPaused() const { return scanPaused_; }
    // Block until the scan task acknowledges the pause. Returns false on timeout.
    bool waitForScanPaused(uint32_t timeoutMs);
    // Reader connection — only safe to drive directly while isScanPaused() is
    // true; otherwise it races the scan loop on the SPI bus.
    NFCConnectionI* getDiagConnection() { return connection_; }

    // Dependency injection for testing
    void setConnection(NFCConnectionI* conn) { connection_ = conn; }
    void resetWriteState() {
        // Reboot path: if a raw sidecar was still in flight, the physical
        // write never happened (the scan task is gone), so release it the same
        // way every terminal execution path does — the deduction stays pending
        // in NVS and retries on the next scan (#329).
        rawWriteSlot_.releaseAny();
        openTag3DPatchState_ = OpenTag3DPatchState::Empty;
        openTag3DPatchRequestId_ = 0;
        memset(&openTag3DPatch_, 0, sizeof(openTag3DPatch_));
        // Drain write queue
        if (writeQueue) {
            NFCWriteRequest dummy;
            while (xQueueReceive(writeQueue, &dummy, 0) == pdTRUE) {}
        }
    }

    // Generic tag resolved Spoolman data (set after UID lookup, cleared on tag remove)
    void setGenericTagSpoolInfo(const GenericTagSpoolInfo& info);
    void getGenericTagSpoolInfo(GenericTagSpoolInfo& out);
    void clearGenericTagSpoolInfo();

    // Recent spools history (RAM only)
    static constexpr size_t MAX_RECENT_SPOOLS = 10;
    size_t getRecentSpools(RecentSpoolEntry* entries, size_t maxEntries);
    void updateRecentSpoolSyncStatus(const char* spool_id, bool synced);

private:
    NFCManager() = default;
    NFCManager(const NFCManager&) = delete;
    NFCManager& operator=(const NFCManager&) = delete;

    // Hardware connection (injected or created internally)
    NFCConnectionI* connection_ = nullptr;
    bool ownsConnection_ = false;

    // Cooperative diagnostic pause handshake (self-test wizard, #253)
    std::atomic<uint8_t> pauseHolders_{0};
    std::atomic<bool> scanPaused_{false};

    // Scan task
    static void scanTaskFunc(void* param);
    void scanLoop();
    bool prepareRF();
    bool isSkippableDuplicate(const uint8_t* uid, uint8_t uidLength);
    void recordSelectedUid(const uint8_t* uid, uint8_t uidLength);
    void clearSelectedUid();
    void handleNewTag(uint8_t* uid, uint8_t uidLength);
    void handleTagAbsent();

    // Internal operations
    bool readAndParseTag(uint8_t* uid, uint8_t uid_length);
    void readAndProcessISO14443Tag(const uint8_t* uid, uint8_t uidLength, const TagScanResult& scan);
    uint16_t readNdefPayload(const struct NdefRecord& rec, const uint8_t* pageData, uint16_t bytesRead,
                              uint8_t* outBuf, uint16_t outBufSize, uint16_t maxPages = 0);
    bool formatNewSpool();
    TagScanResult classifyTag(const uint8_t* uid, uint8_t uid_length);
    void sendOpenPrintTagMessage(bool suppress_spoolman_sync = false);
    void sendBlankTagMessage();
    void sendGenericTagMessage();
    void sendTigerTagMessage(const TigerTagData& tt);
    void sendOpenTag3DMessage(const opentag3d_t& ot3d);
    void sendOpenSpoolMessage(const char* uid, const OpenSpoolData& data);
    void sendTagRemovedMessage();
    void processWriteQueue();
    bool executeWrite(const NFCWriteRequest& request);
    bool validateWriteUid(const char* expectedUid, const char* writeType);
    bool checkWriteCapacity(uint8_t startPage, uint8_t pageCount, const char* writeType);
    bool executeTigerTagWrite(const NFCWriteRequest& request);
    bool verifyISO14443Readback(uint8_t startPage, uint8_t pageCount, const uint8_t* expected);
    bool tigertagVerifyAndFinish(const NFCWriteRequest& request, const char* how);
    bool ndefVerifyAndFinish(const char* what, uint8_t pagesNeeded, const uint8_t* ndefBuf, uint16_t ndefLen);
    bool executeOpenTag3DWrite(const NFCWriteRequest& request);
    bool executeOpenSpoolWrite(const NFCWriteRequest& request);
    bool executeAtomicWrite(const NFCWriteRequest& request);
    bool readBambuTag(const uint8_t* uid, uint8_t uidLength, BambuTagData& out);
    void sendBambuDetectedMessage();
    void forceRescan();
    void sendSpoolUpdatedMessage(uint32_t request_id, NFCWriteType type, bool success);

    // Deduplication
    void markRequestCompleted(uint32_t request_id);
    bool isDuplicateSpool(const uint8_t* uid, uint8_t uid_length);


    // State
    CurrentSpoolState currentSpool;
    uint8_t lastSeenUid[8];      // ISO15693 uses 8-byte UID
    uint8_t lastSeenUidLength = 0;
    bool lastSeenValid = false;
    unsigned long lastSeenMs = 0;            // millis() when last tag was detected
    static constexpr unsigned long SCAN_COOLDOWN_MS = 3000;  // suppress re-reads within 3s
    // UID hex of the tag selected on the reader during the current scan cycle.
    // Scan-task-owned (written in scanLoop/scanOnce, read by validateWriteUid,
    // which only ever runs below processWriteQueue on that same task), so it
    // needs no mutex — same ownership rule as lastSeenUid. Unlike
    // currentSpool.spool_id this is refreshed even when the cooldown dedup
    // skips handleNewTag(), which is the whole point of #276.
    char selectedUidHex_[17] = {0};
    uint8_t absentMisses_ = 0;               // consecutive failed detects while a tag was present
    static constexpr uint8_t TAG_ABSENT_MISS_THRESHOLD = 3;  // ~150ms at 50ms poll before declaring removal

    // Recent spools history (RAM only, most recent first)
    RecentSpoolEntry recentSpools[MAX_RECENT_SPOOLS];
    size_t recentSpoolsCount = 0;
    void addToRecentSpoolsLocked();  // caller must hold tagMutex

    // Last parsed TigerTag data (retained for /api/status)
    TigerTagData lastTigerTag_;
    bool lastTigerTagValid_ = false;

    // Last parsed OpenTag3D data (retained for /api/status)
    opentag3d_t lastOpenTag3D_;
    bool lastOpenTag3DValid_ = false;
    uint8_t openTag3DRawBaseline_[OT3D_MAX_PAYLOAD_SIZE] = {0};
    size_t openTag3DRawBaselineLen_ = 0;
    char openTag3DRawBaselineUid_[17] = {0};
    bool openTag3DRawBaselineValid_ = false;
    bool openTag3DMimeSeen_ = false;
    OpenSpoolData lastOpenSpool_;
    bool lastOpenSpoolValid_ = false;
    BambuTagData lastBambuTag_;
    bool lastBambuTagValid_ = false;
    // A MIFARE read right after a tag arrives often fails while the coupling is still weak, so a
    // failed read is tried again on the next poll; only the last attempt reports "no data".
    static constexpr uint8_t BAMBU_MAX_READ_ATTEMPTS = 3;
    uint8_t bambuReadFailCount_ = 0;         // failed reads since the tag(s) arrived (scan task)

    // Resolved Spoolman data for the current generic UID tag
    GenericTagSpoolInfo lastGenericTagSpoolInfo_ = {};

    // Raw tag write staging slot (filled by HTTP/app tasks, consumed by the
    // scan task), owned by one request id at a time. Released on every
    // terminal path so a refused or failed write never wedges it (#329).
    static constexpr size_t RAW_WRITE_BUFFER_SIZE = 320;
    RawWriteSlot<RAW_WRITE_BUFFER_SIZE> rawWriteSlot_;

    // Release the raw sidecar if it belongs to `uid` (empty uid = release
    // unconditionally). Scan-task context only. Zeroes the buffer so a stale
    // payload can never be written to a later tag.
    enum class OpenTag3DPatchState : uint8_t { Empty, Staged, InFlight };
    opentag3d_patch_t openTag3DPatch_ = {};
    OpenTag3DPatchState openTag3DPatchState_ = OpenTag3DPatchState::Empty;
    uint32_t openTag3DPatchRequestId_ = 0;

    // Scan-task-owned work areas. Keeping these out of nested read/write
    // frames preserves the 8192-byte NFC task stack at the 500-byte ceiling.
    uint8_t openTag3DPayloadScratch_[OT3D_MAX_PAYLOAD_SIZE] = {0};
    uint8_t ndefScratch_[532] = {0};

    void clearOpenTag3DRawBaselineLocked() {
        openTag3DRawBaselineValid_ = false;
        openTag3DRawBaselineLen_ = 0;
        openTag3DRawBaselineUid_[0] = '\0';
    }
    bool writeRawTag(const NFCWriteRequest& request);
    opt_tag_t writeScratchTag_;   // Reused by scan task write path to avoid large stack frames
    AtomicWriteFields atomicWriteFields_;  // Sidecar for WRITE_ATOMIC (filled by HTTP, consumed by scan task)

    // Write queue (FreeRTOS)
    QueueHandle_t writeQueue = nullptr;
    SemaphoreHandle_t tagMutex = nullptr;

    // Completed request tracking (circular buffer)
    static constexpr size_t COMPLETED_REQUESTS_SIZE = 32;
    uint32_t completedRequests[COMPLETED_REQUESTS_SIZE];
    size_t completedRequestsIndex = 0;
    SemaphoreHandle_t completedMutex = nullptr;
    static std::atomic<uint32_t> s_write_request_id_counter;

    // Task handle
    TaskHandle_t scanTaskHandle = nullptr;

    // NFC watchdog: recovery after consecutive failures
    static constexpr uint32_t RECOVERY_THRESHOLD = 600;   // ~30s at 50ms/scan
    static constexpr uint32_t RESTART_THRESHOLD = 1200;    // ~60s at 50ms/scan
    static constexpr uint32_t NFC_WDT_TIMEOUT_S = 30;     // Task watchdog timeout
    uint32_t consecutiveFailures_ = 0;
    void attemptRecovery();
    void reportWdtPhaseIfCrashed();  // wdt forensics: print pre-reset scan phase

    // Write batch tracking: prevents tag re-reads during batched writes
    volatile bool suppressReDetection_ = false;
    // Set by forceRescan() / requestCurrentSpool() / unverified raw write: the next detect of
    // the current tag must be read, not deduped. Cleared when a read starts.
    std::atomic<bool> forceReread_{false};
    char suppressReDetectionUid_[17] = {0};
    volatile bool batchHadSuppressSync_ = false;  // Track if any write in batch had suppress_sync

    // Last finished write (scan task writes it under tagMutex; web reads it)
    bool tagCanHold(size_t bytes, const char* what);  // ISO15693 size check before a full write
    // Reason for the write in progress, set on failure. Scan task only (written
    // in tagCanHold/processWriteQueue, no mutex): other tasks read the copy in
    // writeResults_ through getWriteResult().
    char writeError_[96] = {0};
    // UID length of the tag selected this scan cycle, as detected (0 = none).
    // Scan task only, same ownership as selectedUidHex_.
    uint8_t selectedUidLen_ = 0;
    // Finished writes, newest at writeResultNext_ - 1, so overlapping writes
    // can each be checked by request ID (scan task writes, web reads, both
    // under tagMutex)
    struct WriteResult {
        uint32_t requestId;
        bool ok;
        char error[96];
    };
    // A full queue can finish after a writer page's own write before its first
    // poll, so keep that many results plus its own
    static constexpr uint8_t WRITE_RESULTS_KEPT = WRITE_QUEUE_LEN + 1;
    WriteResult writeResults_[WRITE_RESULTS_KEPT] = {};
    uint8_t writeResultNext_ = 0;
    uint8_t writeResultCount_ = 0;
};

#endif // NFC_MANAGER_H
