#ifndef SPOOLMAN_MANAGER_H
#define SPOOLMAN_MANAGER_H

#include <atomic>
#include <cstdint>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <string>

#include "SpoolCacheJson.h"
#include "SpoolmanTags.h"
#include "SpoolmanScanPing.h"

struct AppMessage;

struct SpoolmanSyncRequest {
    char spool_id[17];           // NFC tag UID hex string
    uint8_t material_type;       // OPT_MATERIAL_TYPE_PLA, etc.
    char manufacturer[33];       // Brand name from tag
    uint8_t color[4];            // RGBA from tag
    float remaining_weight_g;    // Remaining weight in grams
    float initial_weight_g;      // Full spool weight in grams
    float density;               // g/cm3 (from tag, or default)
    float diameter;              // mm (from tag, or default)
    int32_t spoolman_id;         // Spoolman ID from tag (-1 if absent)
    char material_name[32];      // Custom material name (e.g. "Blood Red PLA")
    int16_t min_print_temp;      // Min extruder temp C (0 = not set)
    int16_t max_print_temp;      // Max extruder temp C (0 = not set)
    int16_t min_bed_temp;        // Min bed temp C (0 = not set)
    int16_t max_bed_temp;        // Max bed temp C (0 = not set)
    // Extra field data (written opportunistically — ignored if fields don't exist in Spoolman)
    char aspect[16];             // TigerTag aspect: "Silk", "Wood", "Matt" etc.
    uint8_t dry_temp;            // Drying temp C (0 = not set)
    uint8_t dry_time_hours;      // Drying time hours (0 = not set)
    char tag_format[16];         // "OpenPrintTag", "TigerTag"
    bool lookup_only;            // True = UID lookup only, do not sync/write
    // Lookup of a UID-only tag: first book a deduction stored for this UID
    // that Spoolman could not take before (does nothing when none is stored).
    bool apply_pending;
};

struct SpoolDetails {
    int32_t spoolman_id;
    float remaining_weight_g;
    float initial_weight_g;      // capacity
    char color_hex[8];           // "#RRGGBB\0"
    char manufacturer[64];       // vendor name
    char material_type[32];      // e.g., "PLA", "PETG"
    int16_t extruder_temp;       // Spoolman settings_extruder_temp (0 = not set)
    int16_t bed_temp;            // Spoolman settings_bed_temp (0 = not set)
    float density;               // g/cm³ from filament record (0 = not set)
    float diameter_mm;           // mm from filament record (0 = not set)
    bool weight_known;           // Spoolman gave remaining_weight; else remaining_weight_g is a fallback
    bool valid;                  // indicates successful retrieval
};

class SpoolmanManager {
public:
    static SpoolmanManager& getInstance();
    bool begin(SemaphoreHandle_t httpMutex);
    bool startTask();  // true only if the sync task is live
    bool enqueueSync(const SpoolmanSyncRequest& req);
    bool isConfigured() const;
    bool getSpoolDetails(int32_t spoolmanId, SpoolDetails& outDetails);
    void invalidateCachedSpoolmanId(const char* spoolId);
    // Pre-emptively link the next detected tag to an existing spool instead of auto-creating.
    // Set before write flow starts; consumed on first tag sync within PENDING_LINK_TIMEOUT_MS.
    // Returns the pick's number, which the status reports alongside its result.
    uint32_t setPendingLink(int32_t spoolId);

    // Pending-link state machine for the web UI's link-only flow. Distinguishes
    // a link consumed by a sync (with the actual PATCH outcome and the tag that
    // took it) from one that expired unconsumed — the UI must never claim
    // "linked" on an expiry or a failed PATCH.
    // Linking: a sync took the pick and has not recorded its result yet.
    enum class PendingLinkState : uint8_t { Idle, Armed, Consumed, Expired, Linking };
    struct PendingLinkStatus {
        PendingLinkState state = PendingLinkState::Idle;
        uint32_t gen = 0;           // number of the newest pick; results are for that pick only
        int32_t spoolId = -1;       // armed target, or consumed link's spool
        uint32_t remainingMs = 0;   // Armed only
        bool linkOk = false;        // Consumed only: did the nfc_id PATCH succeed
        char uid[17] = {0};         // Consumed only: tag that took the link
    };
    PendingLinkStatus getPendingLinkStatus();

    // Snapshot of a spool's identity-relevant state from one bounded GET —
    // feeds both resolution (archived/nfc_id/link) and reconciliation
    // (filament identity, remaining weight) so the sync path fetches once.
    struct SpoolCore {
        bool archived = false;
        bool userLinked = false;
        int32_t filamentId = -1;
        float remainingWeight = -1.0f;
        char nfcId[40] = {0};            // stored double-quoted in Spoolman
        bool nfcIdTruncated = false;     // stored nfc_id longer than nfcId
        uint8_t nativeTagCount = 0;      // Spoolman v0.27+ tags[] on this spool (#334)
        char filamentMaterial[32] = {0};
        char filamentColor[16] = {0};
    };

    // Result of resolving "which Spoolman spool does this tag denote" (#224).
    // Provenance matters: user picks and user-linked spools are authoritative
    // and must never be auto-archived or re-pointed; lookupFailed means
    // transport/parse failure and callers must NOT create (a failed lookup
    // misread as not-found mints duplicates — the #218 family).
    struct SpoolResolution {
        int32_t spoolId = -1;      // >= 0 resolved
        int32_t filamentId = -1;   // filament of the resolved spool, -1 unknown
        bool userLinked = false;   // spool carries the nfc_link "user" stamp
        bool lookupFailed = false; // transport/parse failure — do not create
        bool coreValid = false;    // core below holds a fresh spool snapshot
        SpoolCore core;
        enum class Source : uint8_t { None, UserPick, NativeTag, NfcId, TagId, Cache } source = Source::None;
    };

    // THE identity resolver (#224): one precedence for every tag→spool client
    // (sync, enrichment, registration, deduction, reader lookup):
    //   1. global match (active spools only, streamed): a native Spoolman tag
    //      wins, else extra.nfc_id — same winner rule as the middleware (#334)
    //   2. tag-stored spoolman_id — validated (exists, unarchived, nfc_id
    //      empty-or-matching); a tag pointing at another tag's spool is stale
    //   3. cached uid→id — validated identically; invalid entries are evicted
    //      here (single choke point for stale-cache handling)
    // Pass tagSpoolmanId = -1 when the tag carries none. Does NOT take the
    // HTTP mutex — caller must hold g_httpMutex.
    SpoolResolution resolveSpoolByUidNoLock(const char* uid, int32_t tagSpoolmanId = -1);

    // Streaming UID → spool id lookup, native tag or nfc_id (no spool-count
    // cap, archived spools excluded). Does NOT take the HTTP mutex — the caller must already hold the
    // shared g_httpMutex. Returns id >= 0 on match, -1 not found, -2 lookup
    // failed (transport/parse) — callers must not create on -2.
    int findSpoolIdByUidNoLock(const char* uid);

    // Streaming vendor search by exact name (case-insensitive); canonical name
    // copied to outName on match. Does NOT take the HTTP mutex — caller must
    // hold g_httpMutex. Returns id >= 0, -1 not found, -2 lookup failed —
    // callers must not create on -2.
    int findVendorNoLock(const char* name, char* outName = nullptr, size_t outNameSize = 0);

    // Streaming filament search (per-vendor when vendorId > 0, unfiltered
    // otherwise); tiered match: exact material+color+name, else material+color.
    // Does NOT take the HTTP mutex — caller must hold g_httpMutex. Returns
    // id >= 0, -1 not found, -2 lookup failed — callers must not create on -2.
    int findFilamentNoLock(int vendorId, const char* material, const char* colorHex6, const char* name);

    // Spoolman v0.27+ native tags (#334), dual-written beside extra.nfc_id.
    // Caller holds g_httpMutex. No-op (Skipped) on servers without native tags.
    // allowMoveFromActive: only an explicit user action may take a tag from
    // another active spool; an archived holder always gives it up. Failed
    // means the tag is not on spoolId: report it so the caller retries.
    using NativeTagResult = ::NativeTagResult;
    NativeTagResult linkNativeTagNoLock(int32_t spoolId, const char* uid, const char* tagFormat,
                                        bool allowMoveFromActive);

    // Deduct weight directly in Spoolman for non-writable tags.
    // Returns grams actually deducted. `success` (optional) reports whether
    // Spoolman accepted the operation — a spool already at 0 g succeeds with a
    // 0 g deduction, which a bare 0.0f return cannot distinguish from failure.
    float deductFromSpoolman(const char* uid, float grams, bool* success = nullptr);

    // RAM spool-picker cache (#248). Refresh runs only on the SpoolmanSync
    // task; readers (web task) hold the cache mutex between lock/unlock.
    bool spoolCacheLockRead(TickType_t timeout);
    const CachedSpool* spoolCacheRecords(size_t& countOut);  // valid between LockRead/UnlockRead
    void spoolCacheUnlockRead();
    void requestSpoolCacheRefresh();  // safe from any task

    // Tells Spoolman 0.27+ a tag was scanned (POST /api/v1/tag/scan, #402).
    // Any task, never blocks: the UID waits in a small mailbox for the sync
    // task. Same UID within 2 s is skipped; a UID that is not hex is dropped.
    void reportScan(const char* uid, const char* tagFormat);

private:
    struct SpoolIdCacheEntry {
        char spool_id[17];
        int32_t spoolman_id;
    };

    struct SyncStateCache {
        char spool_id[17];           // NFC tag UID
        int32_t spoolman_id;         // resolved Spoolman spool ID
        int32_t filament_id;         // resolved filament ID
        float remaining_weight_g;    // last synced weight
        uint32_t synced_at_ms;       // millis() when last synced
    };

    SpoolmanManager() = default;
    SpoolmanManager(const SpoolmanManager&) = delete;
    SpoolmanManager& operator=(const SpoolmanManager&) = delete;

    static void taskFunc(void* param);
    void taskLoop();
    bool syncSpool(const SpoolmanSyncRequest& req, int& resolvedSpoolmanId);
    bool lookupSpoolByUid(const char* uid, SpoolDetails& outDetails);
    // Bounded single-spool GET filling SpoolCore. Returns false on HTTP/parse failure.
    // With tagKey set, also copies that tag's stored format into tagFormat
    // ("" when the spool has no such tag or the format is not a safe token),
    // and sets holdsTag when the spool has that tag.
    bool fetchSpoolCore(int32_t spoolId, SpoolCore& out, const char* tagKey = nullptr,
                        char* tagFormat = nullptr, size_t tagFormatSize = 0, bool* holdsTag = nullptr);
    static bool spoolUsableForUid(const SpoolCore& core, const char* uid);
    // Tier-1 match over the streamed spool list. Returns id >= 0, -1 not found,
    // -2 lookup failed; source reports which tier matched.
    int matchSpoolListNoLock(const char* uid, UidMatchSource* source);
    NativeTagSupport nativeTagSupportNoLock();
    bool nativeTagCatchUpNoLock(const SpoolResolution& r, const SpoolmanSyncRequest& req);
    bool stampUserPickNoLock(int32_t spoolId, const char* uid);
    void noteSpoolList(bool complete, uint32_t spools, bool tagsKeySeen);

    int32_t lookupCachedSpoolmanId(const char* spoolId) const;
    void storeCachedSpoolmanId(const char* spoolId, int32_t spoolmanId);
    bool isSyncCacheHit(const char* spoolId, int32_t spoolmanId, int32_t filamentId, float remainingWeight);
    void storeSyncState(const char* spoolId, int32_t spoolmanId, int32_t filamentId, float remainingWeight);
    void processSyncRequest(const SpoolmanSyncRequest& req, AppMessage& msg);

    QueueHandle_t syncQueue = nullptr;
    SemaphoreHandle_t httpMutex_ = nullptr;
    TaskHandle_t taskHandle = nullptr;
    SpoolIdCacheEntry spoolIdCache_[8] = {};
    uint8_t spoolIdCacheWriteIndex_ = 0;
    SyncStateCache syncStateCache_[8] = {};
    uint8_t syncStateCacheWriteIndex_ = 0;
    SemaphoreHandle_t cacheMutex_ = nullptr;

    static constexpr size_t QUEUE_SIZE = 4;
    // 10240: the streaming matchers put a ~1.1KB json_reader in the sync call
    // tree — measured HWM floor dropped to 1232 free of 8192 on bench (phase 2
    // slice 3). Prior history: canary panic at 6144, ~1.7KB floor at 8192.
    static constexpr size_t TASK_STACK_SIZE = 10240;
    static constexpr UBaseType_t TASK_PRIORITY = 1;
    static constexpr TickType_t HTTP_MUTEX_TIMEOUT = pdMS_TO_TICKS(10000);
    static constexpr uint32_t SYNC_CACHE_TTL_MS = 2 * 60 * 60 * 1000;  // 2 hours
    static constexpr uint32_t PENDING_LINK_TIMEOUT_MS = 120000;         // 2 minutes

    std::atomic<uint8_t> nativeTagSupport_{static_cast<uint8_t>(NativeTagSupport::Unknown)};

    PendingPick pendingPick_;
    uint32_t pickGen_ = 0;       // newest pick set
    uint32_t pickTakenGen_ = 0;  // newest pick a sync took
    portMUX_TYPE pendingPickMux_ = portMUX_INITIALIZER_UNLOCKED;  // guards the three above

    // Outcome of the most recent consumed link — written by the sync task,
    // read by the web task; guarded by cacheMutex_ (multi-field consistency)
    struct LinkResult {
        int32_t spoolId = -1;
        bool ok = false;
        uint32_t atMs = 0;
        char uid[17] = {0};
        uint32_t gen = 0;  // the pick this result belongs to
    };
    LinkResult lastLinkResult_;
    void recordLinkResult(int32_t spoolId, bool ok, const char* uid, uint32_t gen);

    struct ScanPingMuxLock {
        portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
        void lock() { portENTER_CRITICAL(&mux); }
        void unlock() { portEXIT_CRITICAL(&mux); }
    };
    ScanPingMailbox<ScanPingMuxLock> scanPings_;
    static constexpr TickType_t SCAN_PING_MUTEX_TIMEOUT = pdMS_TO_TICKS(2000);
    // noinline: its ~700 B of buffers must not sit in taskLoop's frame under the sync call tree
    __attribute__((noinline)) void sendScanPings();

    bool spoolCacheEnsureAllocated();
    bool parseSpoolCacheStream();  // caller holds httpMutex_ and cacheMutex_
    void refreshSpoolCache();

    static constexpr size_t SPOOL_CACHE_CAP = 150;
    static constexpr uint32_t SPOOL_CACHE_TTL_MS = 60000;
    SemaphoreHandle_t spoolCacheMutex_ = nullptr;  // never held with cacheMutex_
    CachedSpool* spoolCache_ = nullptr;      // allocated once at first refresh
    size_t spoolCacheCount_ = 0;
    bool spoolCacheValid_ = false;
    bool spoolCacheOverCap_ = false;         // >150 spools: fallback for this boot
    uint32_t spoolCacheRefreshedAt_ = 0;
    std::atomic<bool> spoolCacheRefreshRequested_{false};
};

#endif // SPOOLMAN_MANAGER_H
