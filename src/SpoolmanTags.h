#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <ctype.h>
#include <stdlib.h>
#include <strings.h>

constexpr size_t SPOOLMAN_UID_MAX = 64;                    // Spoolman normalize_uid limit
constexpr size_t SPOOLMAN_UID_BUF = SPOOLMAN_UID_MAX + 1;

inline bool spoolmanNormalizeUid(const char* in, char* out, size_t outSize) {
    if (out == nullptr || outSize == 0) return false;
    out[0] = '\0';
    if (in == nullptr) return false;

    char buf[SPOOLMAN_UID_MAX + 3];
    size_t n = 0;
    for (const char* p = in; *p != '\0'; ++p) {
        unsigned char c = (unsigned char)*p;
        if (isspace(c) || c == ':' || c == '_' || c == '.' || c == '-' || c == '"') continue;
        if (n >= sizeof(buf)) return false;  // longer than "0X" + 64 hex digits
        buf[n++] = (char)toupper(c);
    }

    const char* rest = buf;
    if (n >= 2 && buf[0] == '0' && buf[1] == 'X') {
        rest += 2;
        n -= 2;
    }
    if (n == 0 || n > SPOOLMAN_UID_MAX) return false;
    for (size_t i = 0; i < n; ++i) {
        if (!isxdigit((unsigned char)rest[i])) return false;
    }
    if (n + 1 > outSize) return false;
    memcpy(out, rest, n);
    out[n] = '\0';
    return true;
}

// Rewrites uid in place to its canonical form (never longer than the input).
// False, uid untouched, when it does not normalize.
inline bool spoolmanCanonicalizeUid(char* uid, size_t size) {
    char key[SPOOLMAN_UID_BUF];
    if (uid == nullptr || !spoolmanNormalizeUid(uid, key, sizeof(key))) return false;
    size_t n = strlen(key);
    if (n + 1 > size) return false;
    memcpy(uid, key, n + 1);
    return true;
}

enum class UidMatchSource : uint8_t { None, NfcId, Native };

class SpoolUidMatcher {
public:
    static constexpr size_t MAX_LEGACY = 4;

    SpoolUidMatcher() { begin(nullptr); }

    // Returns false when uid does not normalize; then nothing ever matches.
    bool begin(const char* uid) {
        keyValid_ = spoolmanNormalizeUid(uid, key_, sizeof(key_));
        if (!keyValid_) key_[0] = '\0';
        nativeId_ = -1;
        legacyBest_ = -1;
        legacyCount_ = 0;
        legacyMore_ = false;
        tagsKey_ = false;
        spools_ = 0;
        beginSpool();
        return keyValid_;
    }

    void beginSpool() {
        curId_ = -1;
        curArchived_ = false;
        curNfc_ = false;
        curNative_ = false;
    }

    void spoolId(int32_t id) { curId_ = id; }
    void spoolArchived(bool archived) { curArchived_ = archived; }

    void nfcId(const char* raw) {
        char norm[SPOOLMAN_UID_BUF];
        curNfc_ = curNfc_ || (keyValid_ && spoolmanNormalizeUid(raw, norm, sizeof(norm)) &&
                  strcmp(norm, key_) == 0);
    }

    // A spool may carry several tags; any one of them matching counts
    void nativeTag(const char* raw) {
        char norm[SPOOLMAN_UID_BUF];
        curNative_ = curNative_ || (keyValid_ && spoolmanNormalizeUid(raw, norm, sizeof(norm)) &&
                                    strcmp(norm, key_) == 0);
    }

    void tagsKey() { tagsKey_ = true; }

    void endSpool() {
        spools_++;
        if (!keyValid_ || curArchived_ || curId_ < 0) return;
        if (curNative_ && curId_ > nativeId_) nativeId_ = curId_;
        if (curNfc_) {
            if (curId_ > legacyBest_) legacyBest_ = curId_;
            if (legacyCount_ < MAX_LEGACY) legacy_[legacyCount_++] = curId_;
            else legacyMore_ = true;
        }
    }

    int32_t winnerId() const { return nativeId_ >= 0 ? nativeId_ : legacyBest_; }

    UidMatchSource source() const {
        if (nativeId_ >= 0) return UidMatchSource::Native;
        if (legacyBest_ >= 0) return UidMatchSource::NfcId;
        return UidMatchSource::None;
    }

    bool keyValid() const { return keyValid_; }
    bool tagsKeySeen() const { return tagsKey_; }
    uint32_t spoolsSeen() const { return spools_; }

    size_t shadowedLegacy(int32_t* out, size_t cap, bool* more) const {
        if (more != nullptr) *more = false;
        if (source() != UidMatchSource::Native) return 0;
        size_t copied = 0, skippedByCap = 0;
        for (size_t i = 0; i < legacyCount_; ++i) {
            if (legacy_[i] == nativeId_) continue;
            if (out != nullptr && copied < cap) out[copied++] = legacy_[i];
            else ++skippedByCap;
        }
        if (more != nullptr) *more = legacyMore_ || skippedByCap > 0;
        return copied;
    }

private:
    char key_[SPOOLMAN_UID_BUF];
    bool keyValid_;
    int32_t curId_; bool curArchived_; bool curNfc_; bool curNative_;
    int32_t nativeId_; int32_t legacyBest_;
    int32_t legacy_[MAX_LEGACY]; size_t legacyCount_; bool legacyMore_;
    bool tagsKey_; uint32_t spools_;
};

enum class NativeTagSupport : uint8_t { Unknown = 0, No = 1, Yes = 2 };

inline NativeTagSupport nativeTagSupportAfterList(NativeTagSupport prev, bool complete,
                                                  uint32_t spools, bool tagsKeySeen) {
    if (!complete || spools == 0) return prev;
    return tagsKeySeen ? NativeTagSupport::Yes : NativeTagSupport::No;
}

inline bool spoolmanVersionAtLeast(const char* v, int major, int minor, int patch) {
    if (v == nullptr || *v == '\0') return false;
    if (*v == 'v' || *v == 'V') ++v;
    if (!isdigit((unsigned char)*v)) return false;
    char* end;
    long vmaj = strtol(v, &end, 10);
    if (*end != '.') return false;
    v = end + 1;
    if (!isdigit((unsigned char)*v)) return false;
    long vmin = strtol(v, &end, 10);
    long vpat = 0;
    if (*end == '.') {
        v = end + 1;
        if (isdigit((unsigned char)*v)) vpat = strtol(v, &end, 10);
    }
    if (vmaj != major) return vmaj > major;
    if (vmin != minor) return vmin > minor;
    return vpat >= patch;
}

inline bool tagLinkStatusOk(int code) { return code == 200 || code == 201; }
inline bool tagUnlinkStatusOk(int code) { return code == 200 || code == 204 || code == 404; }

// Skipped: the server has no native tags. NotChecked: support is unknown
// because the probe failed; nothing was written, a later call probes again.
enum class NativeTagResult : uint8_t { Skipped, Linked, LeftAlone, Failed, NotChecked };

// The tag is where it should be, or the server has no native tags to write.
// Anything else must not be reported as success, so the caller retries.
inline bool nativeTagLinkSettled(NativeTagResult r) {
    return r == NativeTagResult::Linked || r == NativeTagResult::LeftAlone || r == NativeTagResult::Skipped;
}

// The user's pick for the next tag. Set and taken as one unit. gen numbers
// each pick, so a result is only ever reported for the pick it belongs to.
struct PendingPick {
    int32_t spoolId = -1;
    uint32_t setAt = 0;
    uint32_t gen = 0;
};

// Milliseconds from `at` to `now` across a millis() wrap; a time stamped
// after `now` was sampled counts as 0, never as a huge age.
inline uint32_t elapsedSince(uint32_t now, uint32_t at) {
    const int32_t d = static_cast<int32_t>(now - at);
    return d < 0 ? 0 : static_cast<uint32_t>(d);
}

// Next pick number; 0 stays "no pick yet", also across a wrap.
inline uint32_t nextPickGen(uint32_t gen) { return gen + 1 == 0 ? 1 : gen + 1; }

enum class PickTake : uint8_t { None, Expired, Take };

// Takes the pick: clears it and reports its spool, age and number. Expired
// picks are cleared too. Call with the pick's lock held.
inline PickTake takePendingPick(PendingPick& p, uint32_t now, uint32_t timeoutMs, int32_t& spoolId,
                                uint32_t& age, uint32_t& gen) {
    spoolId = p.spoolId;
    age = now - p.setAt;
    gen = p.gen;
    if (p.spoolId <= 0) return PickTake::None;
    p = PendingPick();
    return age < timeoutMs ? PickTake::Take : PickTake::Expired;
}

enum class PickPhase : uint8_t { Idle, Armed, Expired, Linking, Done };

// What the link UI sees for the newest pick (newestGen, 0 = none set yet).
// armed/armedFresh: it still waits, inside its window or not. takenGen: the
// newest pick a sync took. resultGen/resultFresh: the pick the last recorded
// result belongs to, and whether that result is recent. An older pick's
// result is never reported as the newest one's.
inline PickPhase pickPhase(bool armed, bool armedFresh, uint32_t newestGen, uint32_t takenGen,
                           uint32_t resultGen, bool resultFresh) {
    if (armed) return armedFresh ? PickPhase::Armed : PickPhase::Expired;
    if (newestGen == 0) return PickPhase::Idle;
    if (resultGen == newestGen) return resultFresh ? PickPhase::Done : PickPhase::Idle;
    if (takenGen == newestGen) return PickPhase::Linking;
    return PickPhase::Idle;
}

enum class UserPickResult : uint8_t { StampFailed, Linked, TagNotMoved };

// A user pick: FIRST the durable stamp (extra.nfc_id plus nfc_link="user")
// on the picked spool, THEN the native tag move. A failed stamp moves
// nothing. If the move does not settle, the stamp keeps the pick from being
// archived or re-pointed, but a native tag still on another active spool
// wins the scan until the user picks again.
template <typename Stamp, typename MoveTag>
UserPickResult applyUserPick(Stamp stamp, MoveTag moveTag) {
    if (!stamp()) return UserPickResult::StampFailed;
    return nativeTagLinkSettled(moveTag()) ? UserPickResult::Linked : UserPickResult::TagNotMoved;
}

// Where an archive attempt left the spool. A failed PATCH may still have
// applied (lost reply), so the re-read decides: rereadArchived is 1 archived,
// 0 active, -1 unreadable.
enum class ArchiveOutcome : uint8_t { Archived, StillActive, Unknown };
inline ArchiveOutcome archiveOutcome(bool patchOk, int rereadArchived) {
    if (patchOk || rereadArchived == 1) return ArchiveOutcome::Archived;
    return rereadArchived == 0 ? ArchiveOutcome::StillActive : ArchiveOutcome::Unknown;
}

enum class TagConflictAction : uint8_t { AlreadyOurs, UnlinkThenLink, LeaveAndWarn, Fail };

// holderArchived: 1 archived, 0 active, -1 unknown (fetch failed)
inline TagConflictAction tagConflictAction(int32_t holderSpoolId, int32_t holderFilamentId,
                                           int holderArchived, bool allowMove,
                                           int32_t targetSpoolId) {
    using A = TagConflictAction;
    if (holderSpoolId <= 0) return holderFilamentId > 0 ? A::LeaveAndWarn : A::Fail;
    if (holderSpoolId == targetSpoolId) return A::AlreadyOurs;
    if (holderArchived < 0) return A::Fail;
    if (holderArchived == 1) return A::UnlinkThenLink;
    if (allowMove) return A::UnlinkThenLink;
    return A::LeaveAndWarn;
}

// Spoolman's format for a native tag, or nullptr when the scanner does not
// know it. A link POST without a format keeps the one Spoolman already has.
inline const char* nativeTagFormat(const char* tagFormat) {
    if (tagFormat != nullptr) {
        if (strcasecmp(tagFormat, "OpenPrintTag") == 0) return "openprinttag";
        if (strcasecmp(tagFormat, "OpenTag3D") == 0) return "opentag3d";
        if (strcasecmp(tagFormat, "TigerTag") == 0) return "tigertag";
        if (strcasecmp(tagFormat, "bambu") == 0) return "bambu";
        if (strcasecmp(tagFormat, "OpenSpool") == 0) return "openspool";
    }
    return nullptr;
}

// A spool's tag row is tag `key` (already normalized).
inline bool tagRowIsKey(const char* key, const char* rowUid) {
    char norm[SPOOLMAN_UID_BUF];
    return key != nullptr && spoolmanNormalizeUid(rowUid, norm, sizeof(norm)) && strcmp(norm, key) == 0;
}

constexpr size_t NATIVE_TAG_FORMAT_MAX = 32;                         // Spoolman Tag.format, characters
constexpr size_t NATIVE_TAG_FORMAT_BUF = NATIVE_TAG_FORMAT_MAX * 4 + 1;  // as UTF-8

// Copies the stored format of a tag row into out when the row's uid is `key`
// (already normalized) and the format is one Spoolman stores: 1..32
// characters, control characters included. A format that does not fit out
// leaves out untouched and returns false: never a cut format.
inline bool storedTagFormatFor(const char* key, const char* rowUid, const char* rowFormat,
                               char* out, size_t outSize) {
    if (key == nullptr || rowFormat == nullptr || out == nullptr || outSize == 0) return false;
    char norm[SPOOLMAN_UID_BUF];
    if (!spoolmanNormalizeUid(rowUid, norm, sizeof(norm)) || strcmp(norm, key) != 0) return false;
    size_t bytes = 0, chars = 0;
    for (const unsigned char* p = (const unsigned char*)rowFormat; *p != '\0'; ++p, ++bytes) {
        if ((*p & 0xC0) != 0x80) chars++;
    }
    if (bytes == 0 || chars > NATIVE_TAG_FORMAT_MAX || bytes + 1 > outSize) return false;
    memcpy(out, rowFormat, bytes + 1);
    return true;
}

// nfcIdTruncated: the stored nfc_id did not fit the caller's buffer. What is
// left of it may read as blank or as this tag, so it counts as another tag's.
inline bool spoolCandidateUsable(bool archived, const char* nfcIdRaw, uint8_t nativeTagCount,
                                 const char* uid, bool nfcIdTruncated = false) {
    char key[SPOOLMAN_UID_BUF];
    if (!spoolmanNormalizeUid(uid, key, sizeof(key))) return false;
    if (archived) return false;
    if (nativeTagCount > 0) return false;
    if (nfcIdTruncated) return false;
    char nfc[SPOOLMAN_UID_BUF];
    if (!spoolmanNormalizeUid(nfcIdRaw, nfc, sizeof(nfc))) {
        // Only a blank field (nothing but quotes, spaces, separators) is
        // unclaimed; any other unparseable value belongs to someone else
        for (const char* p = nfcIdRaw ? nfcIdRaw : ""; *p; ++p) {
            unsigned char c = (unsigned char)*p;
            if (!(isspace(c) || c == ':' || c == '_' || c == '.' || c == '-' || c == '"')) return false;
        }
        return true;
    }
    return strcmp(nfc, key) == 0;
}
