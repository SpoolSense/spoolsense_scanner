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
};

// The 409 holder, when the body names a spool or filament.
inline bool parseTagConflictBody(const char* body, int32_t& spoolId, int32_t& filamentId) {
    spoolId = -1;
    filamentId = -1;
    io::const_buffer_stream stm((const uint8_t*)body, strlen(body));
    json::json_reader reader(stm);
    return readTagConflict(reader, spoolId, filamentId);
}

// Links the native tag `key` (already normalized) to spoolId. A null format
// is left out of the POST. Callables:
//   support()                            -> NativeTagSupport; No skips, Unknown
//                                           returns NotChecked, both without a request
//   post(spool, body, conflict, size)    -> HTTP code; fills conflict on 409
//   del(spool, key)                      -> HTTP code
//   archived(spool)                      -> 1 archived, 0 active, -1 unknown
// Failed means the tag is not on spoolId and the caller must report it, so it
// is retried. A move that fails after the unlink puts the tag back on its
// holder; only if that also fails is the tag left on no spool (trace says so).
template <typename Support, typename Post, typename Del, typename Archived>
NativeTagResult linkNativeTag(int32_t spoolId, const char* key, const char* format,
                              bool allowMoveFromActive, Support support, Post post, Del del,
                              Archived archived, NativeTagTrace& t) {
    t = NativeTagTrace();
    if (spoolId <= 0) return NativeTagResult::Skipped;
    switch (support()) {
        case NativeTagSupport::No: return NativeTagResult::Skipped;
        case NativeTagSupport::Unknown: t.step = "support unknown"; return NativeTagResult::NotChecked;
        case NativeTagSupport::Yes: break;
    }

    // Spoolman links a tag to an archived spool too, and that spool never
    // matches a scan. Checked before the holder is touched.
    int targetArchived = archived(spoolId);
    if (targetArchived != 0) {
        t.step = targetArchived > 0 ? "target archived" : "target state unknown";
        return NativeTagResult::Failed;
    }

    char body[128];
    const int bodyLen = format != nullptr
        ? snprintf(body, sizeof(body), "{\"uid\":\"%s\",\"format\":\"%s\"}", key, format)
        : snprintf(body, sizeof(body), "{\"uid\":\"%s\"}", key);
    if (bodyLen < 0 || static_cast<size_t>(bodyLen) >= sizeof(body)) {
        t.step = "body too long";
        return NativeTagResult::Failed;
    }
    char conflict[256];
    conflict[0] = '\0';

    t.step = "link";
    t.code = post(spoolId, body, conflict, sizeof(conflict));
    if (t.code != 409) return tagLinkStatusOk(t.code) ? NativeTagResult::Linked : NativeTagResult::Failed;

    if (!parseTagConflictBody(conflict, t.holderSpool, t.holderFilament)) {
        t.step = "409 unreadable";
        return NativeTagResult::Failed;
    }
    int holderArchived = -1;
    if (t.holderSpool > 0 && t.holderSpool != spoolId) holderArchived = archived(t.holderSpool);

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
        conflict[0] = '\0';
        int code = post(holder, body, conflict, sizeof(conflict));
        return tagLinkStatusOk(code) ? holder : heldBy(code);
    };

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
    if (tagLinkStatusOk(t.code) || heldBy(t.code) == spoolId) return NativeTagResult::Linked;

    int32_t now = restore();
    if (now == spoolId) {
        t.step = "move landed, reply lost";
        return NativeTagResult::Linked;
    }
    t.step = (now == holder) ? "move failed, restored" : "move failed, tag not restored";
    return NativeTagResult::Failed;
}
