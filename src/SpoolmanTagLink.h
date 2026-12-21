#pragma once

#include <stdio.h>
#include <string.h>
#include "SpoolListWalker.h"
#include "SpoolmanTags.h"

// What the last step of a link did, for the caller's one log line.
struct NativeTagTrace {
    const char* step = "";
    int code = 0;              // HTTP status of the last request, < 0 transport error
    int32_t holderSpool = -1;
    int32_t holderFilament = -1;
    bool changed = false;      // Linked by a POST that put the tag on the spool (new or moved)
};

// The 409 holder, when the body names a spool or filament.
inline bool parseTagConflictBody(const char* body, int32_t& spoolId, int32_t& filamentId) {
    spoolId = -1;
    filamentId = -1;
    io::const_buffer_stream stm((const uint8_t*)body, strlen(body));
    json::json_reader reader(stm);
    return readTagConflict(reader, spoolId, filamentId);
}

// The tag POST body with the format JSON-escaped (control characters as
// \u00XX); a null format is left out. False when it does not fit.
inline bool nativeTagBody(char* body, size_t size, const char* key, const char* format) {
    const int n = snprintf(body, size, "{\"uid\":\"%s\"", key);
    if (n < 0 || static_cast<size_t>(n) >= size) return false;
    size_t len = static_cast<size_t>(n);
    auto put = [&](char c) {
        if (len + 1 >= size) return false;
        body[len++] = c;
        return true;
    };
    if (format != nullptr) {
        for (const char* p = ",\"format\":\""; *p != '\0'; ++p) {
            if (!put(*p)) return false;
        }
        for (const unsigned char* p = (const unsigned char*)format; *p != '\0'; ++p) {
            if (*p < 0x20) {
                static const char hex[] = "0123456789abcdef";
                if (!put('\\') || !put('u') || !put('0') || !put('0') || !put(hex[*p >> 4]) ||
                    !put(hex[*p & 0xF]))
                    return false;
                continue;
            }
            if ((*p == '"' || *p == '\\') && !put('\\')) return false;
            if (!put(static_cast<char>(*p))) return false;
        }
        if (!put('"')) return false;
    }
    if (!put('}')) return false;
    body[len] = '\0';
    return true;
}

// Links the native tag `key` (already normalized) to spoolId. A null format
// is left out of the POST. Spoolman deletes the tag row on unlink, so a move
// re-sends the holder's stored format (the caller's known format wins) and a
// restore re-sends the holder's. Callables:
//   support()                            -> NativeTagSupport; No skips, Unknown
//                                           returns NotChecked, both without a request
//   post(spool, body, conflict, size)    -> HTTP code; fills conflict on 409
//   del(spool, key)                      -> HTTP code
//   state(spool, key, fmt, fmtSize, holds) -> 1 archived, 0 active, -1 unknown; when
//                                           fmt is set, fills it with the stored
//                                           format of tag `key` on that spool, or
//                                           leaves it "" when unknown; when holds
//                                           is set, true if the spool has tag `key`
// Failed means the tag is not on spoolId and the caller must report it, so it
// is retried. A move that fails after the unlink puts the tag back on its
// holder; only if that also fails is the tag left on no spool (trace says so).
// t.changed: Linked, and the tag was not on spoolId before this call.
template <typename Support, typename Post, typename Del, typename State>
NativeTagResult linkNativeTag(int32_t spoolId, const char* key, const char* format,
                              bool allowMoveFromActive, Support support, Post post, Del del,
                              State state, NativeTagTrace& t) {
    t = NativeTagTrace();
    if (spoolId <= 0) return NativeTagResult::Skipped;
    switch (support()) {
        case NativeTagSupport::No: return NativeTagResult::Skipped;
        case NativeTagSupport::Unknown: t.step = "support unknown"; return NativeTagResult::NotChecked;
        case NativeTagSupport::Yes: break;
    }

    // Spoolman links a tag to an archived spool too, and that spool never
    // matches a scan. Checked before the holder is touched.
    bool targetHolds = false;
    int targetArchived = state(spoolId, key, nullptr, 0, &targetHolds);
    if (targetArchived != 0) {
        t.step = targetArchived > 0 ? "target archived" : "target state unknown";
        return NativeTagResult::Failed;
    }

    char body[288];
    static_assert(sizeof(body) >= 23 + SPOOLMAN_UID_MAX + 6 * NATIVE_TAG_FORMAT_MAX,
                  "a 64-char uid and any stored format, escaped, must fit");
    if (!nativeTagBody(body, sizeof(body), key, format)) {
        t.step = "body too long";
        return NativeTagResult::Failed;
    }
    char conflict[256];
    conflict[0] = '\0';

    t.step = "link";
    t.code = post(spoolId, body, conflict, sizeof(conflict));
    if (t.code != 409) {
        if (!tagLinkStatusOk(t.code)) return NativeTagResult::Failed;
        t.changed = !targetHolds;  // Spoolman answers a re-link like a new one
        return NativeTagResult::Linked;
    }

    if (!parseTagConflictBody(conflict, t.holderSpool, t.holderFilament)) {
        t.step = "409 unreadable";
        return NativeTagResult::Failed;
    }
    int holderArchived = -1;
    char holderFormat[NATIVE_TAG_FORMAT_BUF] = "";
    if (t.holderSpool > 0 && t.holderSpool != spoolId) {
        holderArchived = state(t.holderSpool, key, holderFormat, sizeof(holderFormat), nullptr);
    }

    switch (tagConflictAction(t.holderSpool, t.holderFilament, holderArchived, allowMoveFromActive, spoolId)) {
        case TagConflictAction::AlreadyOurs:
            t.step = "already linked";
            return NativeTagResult::Linked;
        case TagConflictAction::LeaveAndWarn:
            t.step = "left on holder";
            return NativeTagResult::LeftAlone;
        case TagConflictAction::Fail:
            t.step = "409 unresolved";
            return NativeTagResult::Failed;
        case TagConflictAction::UnlinkThenLink:
            break;
    }

    const int32_t holder = t.holderSpool;
    const char* storedFormat = holderFormat[0] != '\0' ? holderFormat : nullptr;
    const char* moveFormat = format != nullptr ? format : storedFormat;
    // The spool a 409 names, or -1.
    auto heldBy = [&](int code) {
        int32_t sp = -1, fil = -1;
        if (code != 409 || !parseTagConflictBody(conflict, sp, fil)) return (int32_t)-1;
        return sp;
    };
    // Put the tag back where it was. Returns the spool that has it afterwards,
    // -1 when none is known. A 409 naming the holder means it never left; one
    // naming the target means a move whose reply was lost did land.
    auto restore = [&]() {
        if (!nativeTagBody(body, sizeof(body), key, storedFormat)) return (int32_t)-1;
        conflict[0] = '\0';
        int code = post(holder, body, conflict, sizeof(conflict));
        return tagLinkStatusOk(code) ? holder : heldBy(code);
    };

    // Built before the unlink, so a body that does not fit touches nothing
    if (!nativeTagBody(body, sizeof(body), key, moveFormat)) {
        t.step = "body too long";
        return NativeTagResult::Failed;
    }

    t.step = "unlink";
    t.code = del(holder, key);
    if (!tagUnlinkStatusOk(t.code)) {
        // A transport error may still have removed it on the server
        if (t.code < 0 && restore() != holder) t.step = "unlink lost, tag not restored";
        return NativeTagResult::Failed;
    }

    t.step = "move";
    conflict[0] = '\0';
    t.code = post(spoolId, body, conflict, sizeof(conflict));
    if (tagLinkStatusOk(t.code) || heldBy(t.code) == spoolId) {
        t.changed = true;
        return NativeTagResult::Linked;
    }

    int32_t now = restore();
    if (now == spoolId) {
        t.step = "move landed, reply lost";
        t.changed = true;
        return NativeTagResult::Linked;
    }
    t.step = (now == holder) ? "move failed, restored" : "move failed, tag not restored";
    return NativeTagResult::Failed;
}
