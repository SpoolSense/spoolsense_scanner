#pragma once

// Scan reports to Spoolman 0.27+ (POST /api/v1/tag/scan, #402). The NFC side
// drops a UID in a small mailbox; the Spoolman task sends it. Pure, so the
// body builder, the debounce and the ring are natively testable.

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "SpoolmanTags.h"

constexpr size_t SCAN_PING_UID_BUF = 17;            // same as SpoolmanSyncRequest::spool_id
constexpr size_t SCAN_PING_SLOTS = 4;
constexpr uint32_t SCAN_PING_DEBOUNCE_MS = 2000;
constexpr uint32_t SCAN_PING_MAX_AGE_MS = 10000;    // older reports are dropped, not sent late
constexpr size_t SCAN_PING_READER_ID_MAX = 64;      // Spoolman: ^[A-Za-z0-9._:-]{1,64}$
constexpr size_t SCAN_PING_NAME_MAX = 64;           // Spoolman: max 64 characters
constexpr size_t SCAN_PING_FORMAT_MAX = 32;         // Spoolman: max 32 characters

// Body for a 16-char UID, a full reader_id, a 64-byte name that escapes to 6
// bytes per byte, and a full format: every valid input fits.
constexpr size_t SCAN_PING_BODY_BUF =
    sizeof("{\"uid\":\"") - 1 + (SCAN_PING_UID_BUF - 1) +
    sizeof("\",\"reader_id\":\"") - 1 + SCAN_PING_READER_ID_MAX +
    sizeof("\",\"name\":\"") - 1 + 6 * SCAN_PING_NAME_MAX +
    sizeof("\",\"format\":\"") - 1 + SCAN_PING_FORMAT_MAX +
    sizeof("\"}");

inline bool scanPingReaderIdChar(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '.' || c == '_' || c == ':' || c == '-';
}

// "spoolsense-<deviceId>" with every character outside Spoolman's pattern
// dropped and the result capped at 64. Falls back to "spoolsense" when the
// device id leaves nothing. Returns false only when out is too small.
inline bool scanPingReaderId(const char* deviceId, char* out, size_t outSize) {
    static const char prefix[] = "spoolsense";
    if (out == nullptr || outSize < sizeof(prefix)) return false;
    memcpy(out, prefix, sizeof(prefix));
    size_t len = sizeof(prefix) - 1;
    const size_t cap = outSize - 1 < SCAN_PING_READER_ID_MAX ? outSize - 1 : SCAN_PING_READER_ID_MAX;
    bool dash = false;
    for (const unsigned char* p = (const unsigned char*)(deviceId ? deviceId : ""); *p != '\0'; ++p) {
        if (!scanPingReaderIdChar(*p)) continue;
        if (!dash) {
            if (len + 2 > cap) break;
            out[len++] = '-';
            dash = true;
        }
        if (len + 1 > cap) break;
        out[len++] = static_cast<char>(*p);
    }
    out[len] = '\0';
    return true;
}

// The reader's label: the user's own hostname when it is not the default,
// else "SpoolSense <deviceId>". Cut to 64 bytes, never inside a UTF-8
// character. Returns false only when out is too small.
inline bool scanPingName(const char* hostname, const char* defaultHostname, const char* deviceId,
                         char* out, size_t outSize) {
    if (out == nullptr || outSize == 0) return false;
    out[0] = '\0';
    const char* src;
    char fallback[SCAN_PING_NAME_MAX + 1];
    if (hostname != nullptr && hostname[0] != '\0' &&
        (defaultHostname == nullptr || strcmp(hostname, defaultHostname) != 0)) {
        src = hostname;
    } else {
        strcpy(fallback, "SpoolSense");
        const size_t used = strlen(fallback);
        if (deviceId != nullptr && deviceId[0] != '\0') {
            fallback[used] = ' ';
            strncpy(fallback + used + 1, deviceId, sizeof(fallback) - used - 2);
            fallback[sizeof(fallback) - 1] = '\0';
        }
        src = fallback;
    }
    size_t n = strlen(src);
    const size_t cap = outSize - 1 < SCAN_PING_NAME_MAX ? outSize - 1 : SCAN_PING_NAME_MAX;
    if (n > cap) {
        n = cap;
        while (n > 0 && (static_cast<unsigned char>(src[n]) & 0xC0) == 0x80) --n;
    }
    memcpy(out, src, n);
    out[n] = '\0';
    return true;
}

// The scan body. uid and readerId must be non-empty; name and format are left
// out when null or empty. Strings are JSON-escaped (control characters as
// \u00XX). False when it does not fit: never a cut body.
inline bool scanPingBody(char* out, size_t size, const char* uid, const char* readerId,
                         const char* name, const char* format) {
    if (out == nullptr || size == 0) return false;
    out[0] = '\0';
    if (uid == nullptr || uid[0] == '\0' || readerId == nullptr || readerId[0] == '\0') return false;
    size_t len = 0;
    auto put = [&](char c) {
        if (len + 1 >= size) return false;
        out[len++] = c;
        return true;
    };
    auto raw = [&](const char* s) {
        for (; *s != '\0'; ++s) {
            if (!put(*s)) return false;
        }
        return true;
    };
    auto str = [&](const char* s) {
        static const char hex[] = "0123456789abcdef";
        if (!put('"')) return false;
        for (const unsigned char* p = (const unsigned char*)s; *p != '\0'; ++p) {
            if (*p < 0x20) {
                if (!put('\\') || !put('u') || !put('0') || !put('0') || !put(hex[*p >> 4]) ||
                    !put(hex[*p & 0xF]))
                    return false;
                continue;
            }
            if ((*p == '"' || *p == '\\') && !put('\\')) return false;
            if (!put(static_cast<char>(*p))) return false;
        }
        return put('"');
    };
    bool ok = raw("{\"uid\":") && str(uid) && raw(",\"reader_id\":") && str(readerId);
    if (ok && name != nullptr && name[0] != '\0') ok = raw(",\"name\":") && str(name);
    if (ok && format != nullptr && format[0] != '\0') ok = raw(",\"format\":") && str(format);
    ok = ok && put('}');
    if (!ok) {
        out[0] = '\0';
        return false;
    }
    out[len] = '\0';
    return true;
}

// Spoolman answers 200 with the match (ignored). Its OpenAPI also lists 299,
// which documents the websocket event, not an HTTP reply.
inline bool scanPingStatusOk(int code) { return code >= 200 && code <= 299; }

// Same tag reported less than windowMs ago. Unsigned subtraction: wrap safe.
inline bool scanPingDebounced(bool haveLast, const char* lastUid, uint32_t lastAt, const char* uid,
                              uint32_t now, uint32_t windowMs) {
    return haveLast && strcmp(lastUid, uid) == 0 && static_cast<uint32_t>(now - lastAt) < windowMs;
}

// A report still worth sending; now must be sampled after the entry was taken.
inline bool scanPingFresh(uint32_t now, uint32_t at, uint32_t maxAgeMs) {
    return static_cast<uint32_t>(now - at) <= maxAgeMs;
}

struct ScanPingEntry {
    char uid[SCAN_PING_UID_BUF];   // canonical
    const char* format;            // Spoolman format (string literal) or nullptr
    uint32_t at;
};

enum class ScanPingPush : uint8_t { Queued, QueuedDroppedOldest, Debounced, BadUid };

// Fixed ring, oldest dropped when full. Lock guards only the copy in and out;
// it needs lock()/unlock() (a portMUX critical section on the board).
template <typename Lock>
class ScanPingMailbox {
public:
    // bypassDebounce: the scan's answer changed (tag just linked or moved), so
    // it goes out even right after the first report.
    ScanPingPush push(const char* uid, const char* tagFormat, uint32_t now, bool bypassDebounce = false) {
        char key[SPOOLMAN_UID_BUF];
        if (!spoolmanNormalizeUid(uid, key, sizeof(key)) || strlen(key) >= SCAN_PING_UID_BUF) {
            return ScanPingPush::BadUid;
        }
        const char* format = nativeTagFormat(tagFormat);
        ScanPingPush result = ScanPingPush::Queued;
        lock_.lock();
        if (!bypassDebounce && scanPingDebounced(haveLast_, lastUid_, lastAt_, key, now, SCAN_PING_DEBOUNCE_MS)) {
            result = ScanPingPush::Debounced;
        } else {
            strcpy(lastUid_, key);
            lastAt_ = now;
            haveLast_ = true;
            if (count_ == SCAN_PING_SLOTS) {
                head_ = (head_ + 1) % SCAN_PING_SLOTS;
                --count_;
                result = ScanPingPush::QueuedDroppedOldest;
            }
            ScanPingEntry& e = slots_[(head_ + count_) % SCAN_PING_SLOTS];
            strcpy(e.uid, key);
            e.format = format;
            e.at = now;
            ++count_;
        }
        lock_.unlock();
        return result;
    }

    bool pop(ScanPingEntry& out) {
        lock_.lock();
        const bool any = count_ > 0;
        if (any) {
            out = slots_[head_];
            head_ = (head_ + 1) % SCAN_PING_SLOTS;
            --count_;
        }
        lock_.unlock();
        return any;
    }

    // Puts a taken report back as the oldest one, when the ring has room;
    // false (report dropped) when newer scans filled it meanwhile.
    bool requeueFront(const ScanPingEntry& e) {
        lock_.lock();
        const bool room = count_ < SCAN_PING_SLOTS;
        if (room) {
            head_ = (head_ + SCAN_PING_SLOTS - 1) % SCAN_PING_SLOTS;
            slots_[head_] = e;
            ++count_;
        }
        lock_.unlock();
        return room;
    }

    // Drops every waiting report; the debounce memory stays.
    size_t clear() {
        lock_.lock();
        const size_t n = count_;
        count_ = 0;
        lock_.unlock();
        return n;
    }

    size_t size() {
        lock_.lock();
        const size_t n = count_;
        lock_.unlock();
        return n;
    }

private:
    Lock lock_;
    ScanPingEntry slots_[SCAN_PING_SLOTS] = {};
    size_t head_ = 0;
    size_t count_ = 0;
    char lastUid_[SCAN_PING_UID_BUF] = {};
    uint32_t lastAt_ = 0;
    bool haveLast_ = false;
};

// Takes at most `limit` reports (never more than the ring holds), so a
// drain ends even while scans keep refilling the ring. proceed() runs
// before each pop and leaves the report queued when it says stop; send()
// returns false to stop after the report it was given. Returns reports taken.
template <typename Lock, typename Proceed, typename Send>
size_t scanPingDrain(ScanPingMailbox<Lock>& box, size_t limit, Proceed proceed, Send send) {
    if (limit > SCAN_PING_SLOTS) limit = SCAN_PING_SLOTS;
    size_t taken = 0;
    ScanPingEntry e;
    while (taken < limit && proceed() && box.pop(e)) {
        ++taken;
        if (!send(e)) break;
    }
    return taken;
}
