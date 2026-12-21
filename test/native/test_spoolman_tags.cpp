// Spoolman native NFC tags (#334): UID normalization, the winner rule shared
// with the middleware (spoolsense_middleware#126), the streamed spool-list
// walker, support detection, and the tag-link decisions.
#include "../../src/SpoolmanTags.h"
#include "../../src/SpoolListWalker.h"
#include "../../src/SpoolmanTagLink.h"
#include <cstdio>
#include <cstring>

using namespace io;
using namespace json;

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

struct WalkResult {
    bool ok;
    int32_t id;
    UidMatchSource source;
    bool tagsKeySeen;
    uint32_t spools;
    int32_t shadowed[SpoolUidMatcher::MAX_LEGACY];
    size_t shadowedCount;
    bool shadowedMore;
};

static WalkResult walk(const char* json, const char* uid, size_t len = 0) {
    WalkResult r{};
    const_buffer_stream stm((const uint8_t*)json, len ? len : strlen(json));
    json_reader reader(stm);
    SpoolUidMatcher m;
    m.begin(uid);
    r.ok = walkSpoolListForUid(reader, m);
    r.id = m.winnerId();
    r.source = m.source();
    r.tagsKeySeen = m.tagsKeySeen();
    r.spools = m.spoolsSeen();
    r.shadowedCount = m.shadowedLegacy(r.shadowed, SpoolUidMatcher::MAX_LEGACY, &r.shadowedMore);
    return r;
}

static void testNormalize() {
    printf("-- normalize\n");
    char out[SPOOLMAN_UID_BUF];
    CHECK(spoolmanNormalizeUid("04a2b3c4", out, sizeof(out)) && strcmp(out, "04A2B3C4") == 0,
          "lowercase hex uppercases");
    CHECK(spoolmanNormalizeUid("\"DEADBEEF0001\"", out, sizeof(out)) && strcmp(out, "DEADBEEF0001") == 0,
          "JSON quotes stripped (extra.nfc_id form)");
    CHECK(spoolmanNormalizeUid("de:ad:BE:ef:00:01", out, sizeof(out)) && strcmp(out, "DEADBEEF0001") == 0,
          "colons stripped");
    CHECK(spoolmanNormalizeUid("de-ad_be.ef 00\t01", out, sizeof(out)) && strcmp(out, "DEADBEEF0001") == 0,
          "dash, underscore, dot, whitespace stripped");
    CHECK(spoolmanNormalizeUid("0xDEADBEEF", out, sizeof(out)) && strcmp(out, "DEADBEEF") == 0,
          "0x prefix stripped");
    CHECK(spoolmanNormalizeUid("0XdeadBEEF", out, sizeof(out)) && strcmp(out, "DEADBEEF") == 0,
          "0X prefix stripped");
    CHECK(spoolmanNormalizeUid("\"0x:de:ad\"", out, sizeof(out)) && strcmp(out, "DEAD") == 0,
          "0x prefix found after quotes and separators, like the middleware");
    CHECK(!spoolmanNormalizeUid("", out, sizeof(out)), "empty is invalid");
    CHECK(!spoolmanNormalizeUid("\"\"", out, sizeof(out)), "empty quoted nfc_id is invalid");
    CHECK(!spoolmanNormalizeUid("0x", out, sizeof(out)), "bare 0x is invalid");
    CHECK(!spoolmanNormalizeUid("DEADBEEG", out, sizeof(out)), "non-hex is invalid (Spoolman 400)");
    CHECK(!spoolmanNormalizeUid(nullptr, out, sizeof(out)), "null is invalid");
    char longUid[80];
    memset(longUid, 'A', 64); longUid[64] = '\0';
    CHECK(spoolmanNormalizeUid(longUid, out, sizeof(out)), "64 hex chars is valid");
    memset(longUid, 'A', 65); longUid[65] = '\0';
    CHECK(!spoolmanNormalizeUid(longUid, out, sizeof(out)), "65 hex chars is invalid (Spoolman max 64)");
    char small[5];
    CHECK(!spoolmanNormalizeUid("DEADBEEF", small, sizeof(small)), "too-small output buffer is invalid");
}

static void testResolver() {
    printf("-- resolver tiers via the stream walker\n");

    // R1: old server, no tags key
    WalkResult r = walk("[{\"id\":5,\"archived\":false,\"extra\":{\"nfc_id\":\"\\\"AABBCCDD\\\"\"}}]", "AABBCCDD");
    CHECK(r.ok && r.id == 5 && r.source == UidMatchSource::NfcId, "R1 old server: nfc_id match");
    CHECK(!r.tagsKeySeen && r.spools == 1, "R1 old server: no tags key seen");

    // R2: old server, nowhere
    r = walk("[{\"id\":5,\"extra\":{\"nfc_id\":\"\\\"11223344\\\"\"}}]", "AABBCCDD");
    CHECK(r.ok && r.id == -1 && r.source == UidMatchSource::None, "R2 not found");

    // R3: native only (#121 case)
    r = walk("[{\"id\":7,\"extra\":{},\"tags\":[{\"uid\":\"53B5674D740001\",\"format\":\"ntag\","
             "\"added\":\"2026-10-03T00:00:00Z\"}]}]", "53b5674d740001");
    CHECK(r.ok && r.id == 7 && r.source == UidMatchSource::Native, "R3 native-only match");
    CHECK(r.tagsKeySeen, "R3 tags key seen");

    // R4: new server, nfc_id only
    r = walk("[{\"id\":4,\"extra\":{\"nfc_id\":\"\\\"AABBCCDD\\\"\"},\"tags\":[]}]", "AABBCCDD");
    CHECK(r.ok && r.id == 4 && r.source == UidMatchSource::NfcId, "R4 nfc_id fallback on new server");

    // R5: dual-written on one spool
    r = walk("[{\"id\":3,\"extra\":{\"nfc_id\":\"\\\"AABBCCDD\\\"\"},\"tags\":[{\"uid\":\"AABBCCDD\"}]}]", "AABBCCDD");
    CHECK(r.ok && r.id == 3 && r.source == UidMatchSource::Native && r.shadowedCount == 0,
          "R5 dual-written spool: native, no conflict");

    // R6: native on A (2), nfc_id on B (1) — both list orders
    const char* r6a = "[{\"id\":1,\"extra\":{\"nfc_id\":\"\\\"AABBCCDD\\\"\"},\"tags\":[]},"
                      "{\"id\":2,\"extra\":{},\"tags\":[{\"uid\":\"AABBCCDD\"}]}]";
    const char* r6b = "[{\"id\":2,\"extra\":{},\"tags\":[{\"uid\":\"AABBCCDD\"}]},"
                      "{\"id\":1,\"extra\":{\"nfc_id\":\"\\\"AABBCCDD\\\"\"},\"tags\":[]}]";
    r = walk(r6a, "AABBCCDD");
    CHECK(r.ok && r.id == 2 && r.source == UidMatchSource::Native, "R6 native beats nfc_id (legacy first)");
    CHECK(r.shadowedCount == 1 && r.shadowed[0] == 1, "R6 conflict names the legacy spool (legacy first)");
    r = walk(r6b, "AABBCCDD");
    CHECK(r.ok && r.id == 2 && r.source == UidMatchSource::Native, "R6 native beats nfc_id (native first)");
    CHECK(r.shadowedCount == 1 && r.shadowed[0] == 1, "R6 conflict names the legacy spool (native first)");

    // R6b: native on the LOWER id still beats a higher-id nfc_id claim
    r = walk("[{\"id\":2,\"tags\":[{\"uid\":\"AABBCCDD\"}]},"
             "{\"id\":9,\"extra\":{\"nfc_id\":\"\\\"AABBCCDD\\\"\"}}]", "AABBCCDD");
    CHECK(r.ok && r.id == 2 && r.source == UidMatchSource::Native, "R6b native wins over a higher id");

    // R7: stale claimant hidden behind a dual-written spool
    r = walk("[{\"id\":1,\"extra\":{\"nfc_id\":\"\\\"AABBCCDD\\\"\"}},"
             "{\"id\":2,\"extra\":{\"nfc_id\":\"\\\"AABBCCDD\\\"\"},\"tags\":[{\"uid\":\"AABBCCDD\"}]}]", "AABBCCDD");
    CHECK(r.ok && r.id == 2 && r.shadowedCount == 1 && r.shadowed[0] == 1,
          "R7 conflict still names spool 1 behind dual-written spool 2");

    // R8: only on archived spools
    r = walk("[{\"id\":8,\"archived\":true,\"extra\":{\"nfc_id\":\"\\\"AABBCCDD\\\"\"},"
             "\"tags\":[{\"uid\":\"AABBCCDD\"}]}]", "AABBCCDD");
    CHECK(r.ok && r.id == -1, "R8 archived spool never matches (native or nfc_id)");

    // R9: new server, nowhere
    r = walk("[{\"id\":1,\"tags\":[]},{\"id\":2,\"tags\":[]}]", "AABBCCDD");
    CHECK(r.ok && r.id == -1 && r.tagsKeySeen && r.spools == 2, "R9 not found, tags key seen");

    // R10: UID spellings
    r = walk("[{\"id\":6,\"extra\":{\"nfc_id\":\"\\\"04:A2:B3:C4\\\"\"}},"
             "{\"id\":7,\"tags\":[{\"uid\":\"04A2B3C5\"}]}]", "04a2b3c4");
    CHECK(r.ok && r.id == 6, "R10 separated nfc_id matches plain lowercase UID");
    r = walk("[{\"id\":7,\"tags\":[{\"uid\":\"04A2B3C5\"}]}]", "0x04-a2-b3-c5");
    CHECK(r.ok && r.id == 7, "R10 0x + dashes match the native tag");
    r = walk("[{\"id\":7,\"tags\":[{\"uid\":\"04A2B3C5\"}]}]", "\"04A2B3C5\"");
    CHECK(r.ok && r.id == 7, "R10 quoted UID matches the native tag");
    r = walk("[{\"id\":6,\"extra\":{\"nfc_id\":\"AABBCCDD\"}}]", "AABBCCDD");
    CHECK(r.ok && r.id == 6, "R10 unquoted nfc_id still matches");

    // R11: two legacy claimants, highest id wins
    r = walk("[{\"id\":12,\"extra\":{\"nfc_id\":\"\\\"AABBCCDD\\\"\"}},"
             "{\"id\":30,\"extra\":{\"nfc_id\":\"\\\"AABBCCDD\\\"\"}},"
             "{\"id\":20,\"extra\":{\"nfc_id\":\"\\\"AABBCCDD\\\"\"}}]", "AABBCCDD");
    CHECK(r.ok && r.id == 30 && r.source == UidMatchSource::NfcId, "R11 highest legacy id wins");

    // R13: truncated stream
    const char* full = "[{\"id\":1,\"tags\":[{\"uid\":\"AABBCCDD\"}]},{\"id\":2,\"tags\":[]}]";
    r = walk(full, "AABBCCDD", strlen(full) - 12);
    CHECK(!r.ok, "R13 truncated list is a lookup failure, never not-found");
    r = walk("[{\"id\":1,\"tags\":[{\"uid\":\"AABBCCDD\"}]},{\"id\":", "AABBCCDD");
    CHECK(!r.ok, "R13 list cut mid-element is a lookup failure");
    r = walk("", "AABBCCDD");
    CHECK(!r.ok, "R13 empty body is a lookup failure");

    // R14: malformed tag entries
    r = walk("[{\"id\":1,\"tags\":null},{\"id\":2,\"tags\":\"AABBCCDD\"},"
             "{\"id\":3,\"tags\":[\"AABBCCDD\",{\"format\":\"ntag\"},{\"uid\":\"\"},{\"uid\":1234}]}]", "AABBCCDD");
    CHECK(r.ok && r.id == -1 && r.spools == 3, "R14 malformed tags ignored, no match");

    // A numeric uid is malformed, not the hex string 12345678
    r = walk("[{\"id\":4,\"tags\":[{\"uid\":12345678}]}]", "12345678");
    CHECK(r.ok && r.id == -1, "numeric native tag uid never matches");

    // Filament-level tags are product tags, never a spool identity
    r = walk("[{\"id\":4,\"filament\":{\"id\":9,\"tags\":[{\"uid\":\"AABBCCDD\"}],"
             "\"extra\":{\"nfc_id\":\"\\\"AABBCCDD\\\"\"}},\"tags\":[]}]", "AABBCCDD");
    CHECK(r.ok && r.id == -1, "filament tags and filament extra never match a spool");

    // Nested containers inside a tag object do not end the element early
    r = walk("[{\"id\":4,\"tags\":[{\"uid\":\"11111111\",\"meta\":{\"uid\":\"AABBCCDD\"}}]},"
             "{\"id\":5,\"tags\":[{\"uid\":\"AABBCCDD\"}]}]", "AABBCCDD");
    CHECK(r.ok && r.id == 5, "only a tag object's own uid counts");

    // A spool with several native tags: ours may be anywhere in the list
    r = walk("[{\"id\":4,\"tags\":[{\"uid\":\"AABBCCDD\"},{\"uid\":\"11111111\"}]}]", "AABBCCDD");
    CHECK(r.ok && r.id == 4 && r.source == UidMatchSource::Native, "first of two native tags matches");
    r = walk("[{\"id\":4,\"tags\":[{\"uid\":\"11111111\"},{\"uid\":\"AABBCCDD\"}]}]", "AABBCCDD");
    CHECK(r.ok && r.id == 4, "second of two native tags matches");

    // Invalid lookup UID never matches anything
    r = walk("[{\"id\":4,\"extra\":{\"nfc_id\":\"\\\"\\\"\"},\"tags\":[]}]", "");
    CHECK(r.ok && r.id == -1, "empty lookup UID never matches an empty nfc_id");

    // More legacy claimants than the conflict buffer holds
    r = walk("[{\"id\":1,\"extra\":{\"nfc_id\":\"AA\"}},{\"id\":2,\"extra\":{\"nfc_id\":\"AA\"}},"
             "{\"id\":3,\"extra\":{\"nfc_id\":\"AA\"}},{\"id\":4,\"extra\":{\"nfc_id\":\"AA\"}},"
             "{\"id\":5,\"extra\":{\"nfc_id\":\"AA\"}},{\"id\":6,\"tags\":[{\"uid\":\"AA\"}]}]", "AA");
    CHECK(r.ok && r.id == 6 && r.shadowedCount == SpoolUidMatcher::MAX_LEGACY && r.shadowedMore,
          "conflict list caps and reports more");
    {
        const char* j = "[{\"id\":1,\"extra\":{\"nfc_id\":\"AA\"}},{\"id\":2,\"extra\":{\"nfc_id\":\"AA\"}},"
                        "{\"id\":3,\"extra\":{\"nfc_id\":\"AA\"}},{\"id\":6,\"tags\":[{\"uid\":\"AA\"}]}]";
        const_buffer_stream stm((const uint8_t*)j, strlen(j));
        json_reader reader(stm);
        SpoolUidMatcher m;
        m.begin("AA");
        walkSpoolListForUid(reader, m);
        int32_t two[2] = {0, 0};
        bool more = false;
        size_t n = m.shadowedLegacy(two, 2, &more);
        CHECK(n == 2 && two[0] == 1 && two[1] == 2 && more, "small output buffer: returns only what it copied");
    }
}

static void testSupport() {
    printf("-- support detection\n");
    using S = NativeTagSupport;
    CHECK(nativeTagSupportAfterList(S::Unknown, true, 3, true) == S::Yes, "tags key -> Yes");
    CHECK(nativeTagSupportAfterList(S::Unknown, true, 3, false) == S::No, "no tags key -> No");
    CHECK(nativeTagSupportAfterList(S::Yes, true, 3, false) == S::No, "server downgrade -> No");
    CHECK(nativeTagSupportAfterList(S::No, true, 3, true) == S::Yes, "server upgrade -> Yes");
    CHECK(nativeTagSupportAfterList(S::Yes, false, 3, false) == S::Yes, "incomplete list keeps state");
    CHECK(nativeTagSupportAfterList(S::Unknown, true, 0, false) == S::Unknown, "empty list keeps Unknown");
    CHECK(nativeTagSupportAfterList(S::No, true, 0, false) == S::No, "empty list keeps No");

    CHECK(spoolmanVersionAtLeast("0.27.0", 0, 27, 0), "0.27.0 >= 0.27.0");
    CHECK(spoolmanVersionAtLeast("0.27.1", 0, 27, 0), "0.27.1");
    CHECK(spoolmanVersionAtLeast("0.28", 0, 27, 0), "0.28 (no patch)");
    CHECK(spoolmanVersionAtLeast("v1.0.0", 0, 27, 0), "v1.0.0");
    CHECK(spoolmanVersionAtLeast("0.27.0-rc1", 0, 27, 0), "0.27.0-rc1 counts as 0.27.0");
    CHECK(!spoolmanVersionAtLeast("0.26.9", 0, 27, 0), "0.26.9 is older");
    CHECK(!spoolmanVersionAtLeast("0.23.1", 0, 27, 0), "0.23.1 is older");
    CHECK(!spoolmanVersionAtLeast("0.3.0", 0, 27, 0), "0.3.0 is older (numeric, not text)");
    CHECK(!spoolmanVersionAtLeast("", 0, 27, 0), "empty -> false");
    CHECK(!spoolmanVersionAtLeast("dev", 0, 27, 0), "garbage -> false");
    CHECK(!spoolmanVersionAtLeast(nullptr, 0, 27, 0), "null -> false");
}

static void testLinkDecisions() {
    printf("-- link decisions\n");
    using A = TagConflictAction;
    CHECK(tagLinkStatusOk(200) && tagLinkStatusOk(201), "200 and 201 are success");
    CHECK(!tagLinkStatusOk(204) && !tagLinkStatusOk(409) && !tagLinkStatusOk(400) && !tagLinkStatusOk(-1),
          "other codes are not success");
    CHECK(tagUnlinkStatusOk(204) && tagUnlinkStatusOk(200) && tagUnlinkStatusOk(404), "unlink 204/200/404 ok");
    CHECK(!tagUnlinkStatusOk(500) && !tagUnlinkStatusOk(-1), "unlink errors");

    CHECK(tagConflictAction(8, -1, 1, false, 20) == A::UnlinkThenLink, "E2 archived holder -> unlink, relink");
    CHECK(tagConflictAction(8, -1, 1, true, 20) == A::UnlinkThenLink, "E2 archived holder, user move");
    CHECK(tagConflictAction(8, -1, 0, false, 20) == A::LeaveAndWarn, "E3/W3 active holder, no move -> leave");
    CHECK(tagConflictAction(8, -1, 0, true, 20) == A::UnlinkThenLink, "E3/W4 active holder, user move");
    CHECK(tagConflictAction(-1, 9, -1, true, 20) == A::LeaveAndWarn, "E4 filament holder -> leave");
    CHECK(tagConflictAction(-1, -1, -1, true, 20) == A::Fail, "E5 no holder in 409 body -> fail");
    CHECK(tagConflictAction(8, -1, -1, true, 20) == A::Fail, "holder state unknown -> fail, no DELETE");
    CHECK(tagConflictAction(20, -1, 0, false, 20) == A::AlreadyOurs, "holder is the target -> already ours");

    CHECK(strcmp(nativeTagFormat("OpenPrintTag"), "openprinttag") == 0, "format OpenPrintTag");
    CHECK(strcmp(nativeTagFormat("OpenTag3D"), "opentag3d") == 0, "format OpenTag3D");
    CHECK(strcmp(nativeTagFormat("TigerTag"), "tigertag") == 0, "format TigerTag");
    CHECK(strcmp(nativeTagFormat("bambu"), "bambu") == 0, "format bambu");
    CHECK(strcmp(nativeTagFormat("OpenSpool"), "openspool") == 0, "format OpenSpool");
    CHECK(nativeTagFormat("") == nullptr, "F1 empty format -> none, POST keeps the stored one");
    CHECK(nativeTagFormat("NFC+") == nullptr, "F1 NFC+ -> none");
    CHECK(nativeTagFormat("uid_only") == nullptr, "F1 uid_only -> none");
    CHECK(nativeTagFormat("unknown") == nullptr, "F1 unknown -> none");
    CHECK(nativeTagFormat(nullptr) == nullptr, "F1 null format -> none");
}

static void testCandidate() {
    printf("-- tier 2/3 candidate check (R12)\n");
    CHECK(spoolCandidateUsable(false, "", 0, "AABBCCDD"), "empty nfc_id, no tags -> usable");
    CHECK(spoolCandidateUsable(false, "\"aabbccdd\"", 0, "AABBCCDD"), "own quoted nfc_id -> usable");
    CHECK(spoolCandidateUsable(false, "\"AA:BB:CC:DD\"", 0, "AABBCCDD"), "own separated nfc_id -> usable");
    CHECK(spoolCandidateUsable(false, "\"\"", 0, "AABBCCDD"), "blanked nfc_id -> usable");
    CHECK(!spoolCandidateUsable(true, "", 0, "AABBCCDD"), "archived -> stale");
    CHECK(!spoolCandidateUsable(false, "\"unknown\"", 0, "AABBCCDD"), "non-empty junk nfc_id -> claimed, stale");
    CHECK(!spoolCandidateUsable(false, "0x", 0, "AABBCCDD"), "bare 0x nfc_id -> claimed, stale");
    CHECK(spoolCandidateUsable(false, " \" \" ", 0, "AABBCCDD"), "quotes and spaces only -> empty, usable");
    CHECK(!spoolCandidateUsable(false, "\"11223344\"", 0, "AABBCCDD"), "other nfc_id -> stale");
    CHECK(!spoolCandidateUsable(false, "", 1, "AABBCCDD"), "R12 native tag for another UID -> stale");
    CHECK(!spoolCandidateUsable(false, "\"      ", 0, "AABBCCDD", true),
          "T2 cut nfc_id that reads blank -> claimed, stale");
    CHECK(!spoolCandidateUsable(false, "\"AABBCCDD      ", 0, "AABBCCDD", true),
          "T2 cut nfc_id that reads as this tag -> claimed, stale");
    CHECK(spoolCandidateUsable(false, "\"\"", 0, "AABBCCDD", false), "T2 whole blank nfc_id -> still usable");
}

// Spoolman list of one spool whose extra.nfc_id (or tags[0].uid) is `pad`
// spaces between AABBCCDD and "11": whole it is AABBCCDD11, cut at the
// walker's buffer only AABBCCDD is left.
static WalkResult walkPadded(bool nativeTag, size_t pad, const char* uid) {
    static char json[512];
    char val[300];
    size_t n = (size_t)snprintf(val, sizeof(val), "AABBCCDD");
    memset(val + n, ' ', pad);
    snprintf(val + n + pad, sizeof(val) - n - pad, "11");
    if (nativeTag) {
        snprintf(json, sizeof(json), "[{\"id\":7,\"archived\":false,\"tags\":[{\"uid\":\"%s\"}]}]", val);
    } else {
        snprintf(json, sizeof(json), "[{\"id\":7,\"archived\":false,\"extra\":{\"nfc_id\":\"%s\"}}]", val);
    }
    return walk(json, uid);
}

static void testTruncatedValues() {
    printf("-- values longer than the walker's buffer (T1)\n");
    char json[400];
    char val[300];
    memset(val, 'A', 200);
    val[200] = '\0';
    snprintf(json, sizeof(json), "\"%s\"", val);
    char out[16];
    bool cut = false;
    {
        const_buffer_stream stm((const uint8_t*)json, strlen(json));
        json_reader reader(stm);
        reader.read();
        CHECK(readStringValue(reader, out, sizeof(out), &cut) && cut && strlen(out) == 15,
              "T1 readStringValue reports a cut value");
    }
    {
        const char* fits = "\"AABBCCDD\"";
        const_buffer_stream stm((const uint8_t*)fits, strlen(fits));
        json_reader reader(stm);
        reader.read();
        cut = true;
        CHECK(readStringValue(reader, out, sizeof(out), &cut) && !cut && strcmp(out, "AABBCCDD") == 0,
              "T1 readStringValue leaves a whole value uncut");
    }
    {
        const char* exact = "\"AABBCCDDEEFF001\"";  // 15 chars, buffer 16
        const_buffer_stream stm((const uint8_t*)exact, strlen(exact));
        json_reader reader(stm);
        reader.read();
        cut = true;
        CHECK(readStringValue(reader, out, sizeof(out), &cut) && !cut, "T1 a value that just fits is not cut");
    }

    WalkResult r = walkPadded(false, 119, "AABBCCDD");
    CHECK(r.ok && r.id == -1, "T1 nfc_id that fits whole (AABBCCDD11) does not match AABBCCDD");
    r = walkPadded(false, 119, "AABBCCDD11");
    CHECK(r.ok && r.id == 7 && r.source == UidMatchSource::NfcId, "T1 nfc_id that fits whole still matches");
    r = walkPadded(false, 200, "AABBCCDD");
    CHECK(r.ok && r.id == -1, "T1 cut nfc_id never matches the prefix it was cut to");
    r = walkPadded(false, 200, "AABBCCDD11");
    CHECK(r.ok && r.id == -1, "T1 cut nfc_id never matches the whole value either");
    r = walkPadded(true, 200, "AABBCCDD");
    CHECK(r.ok && r.id == -1, "T1 cut tags[].uid never matches");
    r = walkPadded(true, 119, "AABBCCDD11");
    CHECK(r.ok && r.id == 7 && r.source == UidMatchSource::Native, "T1 tags[].uid that fits whole still matches");
}

static void testSmallBodies() {
    printf("-- 409 conflict and /api/v1/info bodies\n");
    auto conflict = [](const char* j, int32_t& sp, int32_t& fil) {
        const_buffer_stream stm((const uint8_t*)j, strlen(j));
        json_reader reader(stm);
        sp = -1; fil = -1;
        return readTagConflict(reader, sp, fil);
    };
    int32_t sp, fil;
    // Exact body seen live on Spoolman v0.27.0 (spoolsense_middleware#122, row 6)
    CHECK(conflict("{\"message\":\"Tag DEADBEEF0001 is already linked to spool 328.\",\"spool_id\":328,"
                   "\"filament_id\":null}", sp, fil) && sp == 328 && fil == -1, "409 spool holder");
    CHECK(conflict("{\"message\":\"x\",\"spool_id\":null,\"filament_id\":12}", sp, fil) && sp == -1 && fil == 12,
          "409 filament holder");
    CHECK(conflict("{\"detail\":{\"spool_id\":5},\"filament_id\":null}", sp, fil) && sp == -1,
          "409 nested spool_id is not the holder");
    CHECK(!conflict("{\"spool_id\":3", sp, fil), "409 truncated body fails");
    CHECK(!conflict("{\"spool_id\":3,\"filament_id\":nu", sp, fil) && sp == -1 && fil == -1,
          "409 body cut after spool_id leaves no holder (never move on a partial body)");
    CHECK(!conflict("", sp, fil), "409 empty body fails");
    CHECK(!conflict("Internal Server Error", sp, fil), "409 non-JSON body fails");

    auto version = [](const char* j, char* out, size_t n) {
        const_buffer_stream stm((const uint8_t*)j, strlen(j));
        json_reader reader(stm);
        return readInfoVersion(reader, out, n);
    };
    char v[24];
    CHECK(version("{\"version\":\"0.27.0\",\"debug_mode\":false,\"automatic_backups\":true,"
                  "\"data_dir\":\"/home/app/.local/share/spoolman\",\"git_commit\":\"bed3f14\"}", v, sizeof(v)) &&
          strcmp(v, "0.27.0") == 0, "info version read");
    CHECK(version("{\"debug_mode\":false,\"version\":\"0.23.1\"}", v, sizeof(v)) && strcmp(v, "0.23.1") == 0,
          "info version not first");
    CHECK(!version("{\"debug_mode\":false}", v, sizeof(v)), "info without version fails");
    CHECK(!version("{\"x\":{\"version\":\"0.27.0\"}}", v, sizeof(v)), "nested version ignored");
}

// One tag on a fake Spoolman. Faults fire once, on the first matching request;
// `applied` means the server did the work and only the reply was lost.
struct FakeTagServer {
    enum Op { Post, Del, Get };
    struct Fault { Op op; int32_t spool; int code; bool applied; bool used; };

    int32_t holderSpool = -1;
    int32_t holderFilament = -1;
    bool archived[64] = {};
    NativeTagSupport support = NativeTagSupport::Yes;
    const char* conflictBody = nullptr;  // overrides the 409 body when set
    Fault faults[4];
    int faultCount = 0;
    int posts = 0, dels = 0, gets = 0;
    int32_t grabAfterDel = -1;  // another client links the tag here right after our DELETE
    const char* linkFormat = "ntag";  // format the caller passes to linkNativeTag
    char format[160] = "";            // stored format of the tag row; a DELETE drops the row
    char bodies[8][256] = {};         // POST bodies in order
    int32_t bodySpool[8] = {};

    // The unescaped "format" value of a POST body; false, out "", when it has none.
    static bool bodyFormat(const char* body, char* out, size_t n) {
        out[0] = '\0';
        const char* p = strstr(body, "\"format\":\"");
        if (p == nullptr) return false;
        p += 10;
        size_t i = 0;
        while (*p != '\0' && *p != '"' && i + 1 < n) {
            if (*p == '\\' && p[1] != '\0') p++;
            out[i++] = *p++;
        }
        out[i] = '\0';
        return true;
    }

    // Lets the first POST to `spool` through as normal, so a later fault on
    // the same spool hits the move instead of the first attempt.
    void passFirstPost(int32_t spool) { faults[faultCount++] = Fault{Post, spool, 409, true, false}; }
    void fail(Op op, int32_t spool, int code, bool applied = false) {
        faults[faultCount++] = Fault{op, spool, code, applied, false};
    }
    Fault* fault(Op op, int32_t spool) {
        for (int i = 0; i < faultCount; i++) {
            Fault& f = faults[i];
            if (!f.used && f.op == op && f.spool == spool) { f.used = true; return &f; }
        }
        return nullptr;
    }
    int post(int32_t spool, const char* body, char* conflict, size_t n) {
        if (posts < 8) {
            snprintf(bodies[posts], sizeof(bodies[0]), "%s", body);
            bodySpool[posts] = spool;
        }
        posts++;
        Fault* f = fault(Post, spool);
        if (f && !f->applied) return f->code;
        int code;
        if (holderFilament > 0) {
            snprintf(conflict, n, "{\"message\":\"x\",\"spool_id\":null,\"filament_id\":%ld}", (long)holderFilament);
            code = 409;
        } else if (holderSpool == spool) {
            // Spoolman 0.27: the holder links again fine; a sent format replaces
            // the stored one, no format keeps it
            char sent[160];
            if (bodyFormat(body, sent, sizeof(sent))) snprintf(format, sizeof(format), "%s", sent);
            code = 200;
        } else if (holderSpool > 0) {
            snprintf(conflict, n, "{\"message\":\"x\",\"spool_id\":%ld,\"filament_id\":null}", (long)holderSpool);
            code = 409;
        } else {
            holderSpool = spool;
            bodyFormat(body, format, sizeof(format));
            code = 201;
        }
        if (code == 409 && conflictBody) snprintf(conflict, n, "%s", conflictBody);
        return f ? f->code : code;
    }
    int del(int32_t spool) {
        dels++;
        Fault* f = fault(Del, spool);
        if (f && !f->applied) return f->code;
        int code = 404;
        if (holderSpool == spool) { holderSpool = grabAfterDel; format[0] = '\0'; code = 204; }
        return f ? f->code : code;
    }
    int state(int32_t spool, const char* key, char* fmt, size_t fmtSize, bool* holds) {
        gets++;
        if (fmt != nullptr && fmtSize > 0) fmt[0] = '\0';
        if (holds != nullptr) *holds = false;
        if (fault(Get, spool)) return -1;
        if (holds != nullptr) *holds = spool == holderSpool;
        if (fmt != nullptr && spool == holderSpool) storedTagFormatFor(key, "DEADBEEF0001", format, fmt, fmtSize);
        return archived[spool] ? 1 : 0;
    }
    int requests() const { return posts + dels + gets; }

    NativeTagResult link(int32_t spool, bool allowMove, NativeTagTrace* trace = nullptr) {
        NativeTagTrace t;
        NativeTagResult r = linkNativeTag(
            spool, "DEADBEEF0001", linkFormat, allowMove,
            [this]() { return support; },
            [this](int32_t sp, const char* body, char* conflict, size_t n) {
                return post(sp, body, conflict, n);
            },
            [this](int32_t sp, const char* key) {
                (void)key;
                return del(sp);
            },
            [this](int32_t sp, const char* k, char* fmt, size_t n, bool* holds) {
                return state(sp, k, fmt, n, holds);
            },
            t);
        if (trace) *trace = t;
        return r;
    }
};

static void testLinkFlow() {
    printf("-- native tag link flow (fake Spoolman)\n");
    using R = NativeTagResult;
    using F = FakeTagServer;
    {
        F s;
        CHECK(s.link(20, false) == R::Linked && s.holderSpool == 20 && s.posts == 1, "L1 free tag links");
    }
    {
        F s; s.holderSpool = 20;
        CHECK(s.link(20, false) == R::Linked && s.holderSpool == 20 && s.dels == 0, "L2 tag already on target");
    }
    {
        F s; s.holderSpool = 8;
        CHECK(s.link(20, false) == R::LeftAlone && s.holderSpool == 8 && s.dels == 0,
              "L3 active holder, automatic link: left alone");
    }
    {
        F s; s.holderSpool = 8;
        CHECK(s.link(20, true) == R::Linked && s.holderSpool == 20 && s.dels == 1, "L4 active holder, user move");
    }
    {
        F s; s.holderSpool = 8; s.archived[8] = true;
        CHECK(s.link(20, false) == R::Linked && s.holderSpool == 20, "L5 archived holder gives the tag back");
    }
    {
        F s; s.holderFilament = 9;
        CHECK(s.link(20, true) == R::LeftAlone && s.holderFilament == 9 && s.dels == 0, "L6 filament holder kept");
    }
    {
        F s; s.fail(F::Post, 20, -1);
        CHECK(s.link(20, false) == R::Failed && s.holderSpool == -1, "L7 link transport error: failed, unchanged");
    }
    {
        F s; s.fail(F::Post, 20, -11, true);
        CHECK(s.link(20, false) == R::Failed, "L8 link reply lost: failed");
        CHECK(s.link(20, false) == R::Linked && s.holderSpool == 20, "L8 retry finds it already ours");
    }
    {
        F s; s.fail(F::Post, 20, 500);
        CHECK(s.link(20, false) == R::Failed && s.holderSpool == -1, "L9 link HTTP 500: failed");
    }
    {
        F s; s.holderSpool = 8; s.conflictBody = "{\"spool_id\":8,\"filament";
        CHECK(s.link(20, true) == R::Failed && s.holderSpool == 8 && s.dels == 0 && s.gets == 1,
              "L10 unreadable 409: failed, no DELETE");
    }
    {
        F s; s.holderSpool = 8; s.conflictBody = "{\"message\":\"x\",\"spool_id\":null,\"filament_id\":null}";
        CHECK(s.link(20, true) == R::Failed && s.holderSpool == 8 && s.dels == 0, "L11 409 without holder: failed");
    }
    {
        F s; s.holderSpool = 8; s.fail(F::Get, 8, -1);
        CHECK(s.link(20, false) == R::Failed && s.holderSpool == 8 && s.dels == 0,
              "L12 holder state unknown: failed, no DELETE");
    }
    {
        F s; s.holderSpool = 8; s.fail(F::Del, 8, 500);
        NativeTagTrace t;
        CHECK(s.link(20, true, &t) == R::Failed && s.holderSpool == 8 && s.posts == 1,
              "L13 unlink HTTP 500: failed, tag stays on holder, no relink");
        CHECK(t.code == 500 && t.holderSpool == 8, "L13 trace names the unlink status and holder");
    }
    {
        F s; s.holderSpool = 8; s.fail(F::Del, 8, -1);
        CHECK(s.link(20, true) == R::Failed && s.holderSpool == 8, "L14 unlink transport error: tag still on holder");
    }
    {
        F s; s.holderSpool = 8; s.fail(F::Del, 8, -1, true);
        NativeTagTrace t;
        CHECK(s.link(20, true, &t) == R::Failed && s.holderSpool == 8,
              "L15 unlink reply lost after it applied: tag put back on holder");
        CHECK(strcmp(t.step, "unlink") == 0, "L15 trace keeps the unlink step");
    }
    {
        // The bug from review round 3: the move POST fails after the unlink.
        // Before the fix the tag was left on no spool and the move reported
        // success to the user; now it goes back to the holder and fails.
        F s; s.holderSpool = 8;
        s.passFirstPost(20);
        s.fail(F::Post, 20, 500);
        NativeTagTrace t;
        CHECK(s.link(20, true, &t) == R::Failed && s.holderSpool == 8, "L16 move HTTP 500: failed, tag restored");
        CHECK(strcmp(t.step, "move failed, restored") == 0, "L16 trace says restored");
    }
    {
        F s; s.holderSpool = 8;
        s.passFirstPost(20);
        s.fail(F::Post, 20, -11, true);
        CHECK(s.link(20, true) == R::Linked && s.holderSpool == 20, "L17 move reply lost but applied: linked");
    }
    {
        F s; s.holderSpool = 8;
        s.passFirstPost(20);
        s.fail(F::Post, 20, -1);
        CHECK(s.link(20, true) == R::Failed && s.holderSpool == 8, "L18 move transport error: failed, restored");
    }
    {
        F s; s.holderSpool = 8;
        s.passFirstPost(20);
        s.fail(F::Post, 20, 500);
        s.fail(F::Post, 8, 500);
        NativeTagTrace t;
        CHECK(s.link(20, true, &t) == R::Failed && s.holderSpool == -1,
              "L19 move and restore both fail: still failed, never success");
        CHECK(strcmp(t.step, "move failed, tag not restored") == 0, "L19 trace says not restored");
    }
    {
        // Another client takes the tag between our unlink and our link
        F s; s.holderSpool = 8; s.grabAfterDel = 30;
        NativeTagTrace t;
        CHECK(s.link(20, true, &t) == R::Failed && s.holderSpool == 30,
              "L20 tag taken by a third spool mid-move: failed, not claimed as linked");
        CHECK(strcmp(t.step, "move failed, tag not restored") == 0, "L20 trace says not restored");
    }
    {
        F s; s.support = NativeTagSupport::No; s.holderSpool = 8;
        CHECK(s.link(20, true) == R::Skipped && s.requests() == 0, "L21 unsupported server: skipped, no requests");
        CHECK(nativeTagLinkSettled(R::Skipped), "L21 skipped counts as settled (sync still succeeds)");
    }
    {
        // /api/v1/info failed before any spool list was seen
        F s; s.support = NativeTagSupport::Unknown; s.holderSpool = 8;
        CHECK(s.link(20, true) == R::NotChecked && s.requests() == 0 && s.holderSpool == 8,
              "L22 support unknown: not checked, no requests, tag stays");
        CHECK(!nativeTagLinkSettled(R::NotChecked), "L22 not checked is never reported as success");
        s.support = NativeTagSupport::Yes;
        CHECK(s.link(20, true) == R::Linked && s.holderSpool == 20, "L22 once support is known the retry links");
    }
    {
        F s; s.archived[20] = true;
        NativeTagTrace t;
        CHECK(s.link(20, false, &t) == R::Failed && s.posts == 0 && s.holderSpool == -1,
              "L23 archived target: failed before any POST");
        CHECK(strcmp(t.step, "target archived") == 0, "L23 trace says target archived");
    }
    {
        F s; s.holderSpool = 8; s.archived[20] = true;
        CHECK(s.link(20, true) == R::Failed && s.holderSpool == 8 && s.posts == 0 && s.dels == 0,
              "L24 archived target, user move: holder untouched");
    }
    {
        F s; s.holderSpool = 8; s.fail(F::Get, 20, -1);
        CHECK(s.link(20, true) == R::Failed && s.holderSpool == 8 && s.posts == 0 && s.dels == 0,
              "L25 target state unreadable: failed, holder untouched");
    }
    {
        CHECK(nativeTagLinkSettled(R::Linked) && nativeTagLinkSettled(R::LeftAlone) &&
              !nativeTagLinkSettled(R::Failed), "L26 settled: linked and left alone yes, failed no");
    }

    // changed: the tag was put on the spool by this call (re-report the scan, #402)
    NativeTagTrace t;
    {
        F s;
        CHECK(s.link(20, false, &t) == R::Linked && t.changed, "N1 free tag linked: changed");
    }
    {
        F s; s.holderSpool = 20;
        CHECK(s.link(20, false, &t) == R::Linked && !t.changed && s.posts == 1,
              "N2 re-link to the spool that holds it (POST 200): not changed");
    }
    {
        F s; s.holderSpool = 8; s.conflictBody = "{\"message\":\"x\",\"spool_id\":20,\"filament_id\":null}";
        CHECK(s.link(20, true, &t) == R::Linked && !t.changed && strcmp(t.step, "already linked") == 0,
              "N3 409 naming the target (already linked): not changed");
    }
    {
        F s; s.holderSpool = 8;
        CHECK(s.link(20, true, &t) == R::Linked && t.changed && s.holderSpool == 20, "N4 moved off an active holder: changed");
    }
    {
        F s; s.holderSpool = 8; s.archived[8] = true;
        CHECK(s.link(20, false, &t) == R::Linked && t.changed, "N5 moved off an archived holder: changed");
    }
    {
        F s; s.holderSpool = 8;
        s.passFirstPost(20);
        s.fail(F::Post, 20, -11, true);
        CHECK(s.link(20, true, &t) == R::Linked && t.changed, "N6 move reply lost but applied: changed");
    }
    {
        F s; s.holderSpool = 8;
        s.passFirstPost(20);
        s.fail(F::Post, 20, 500, true);
        CHECK(s.link(20, true, &t) == R::Linked && t.changed && strcmp(t.step, "move landed, reply lost") == 0,
              "N7 move landed, found by the restore: changed");
    }
    {
        F s; s.holderSpool = 8;
        CHECK(s.link(20, false, &t) == R::LeftAlone && !t.changed, "N8 left on holder: not changed");
    }
    {
        F s; s.fail(F::Post, 20, 500);
        CHECK(s.link(20, false, &t) == R::Failed && !t.changed, "N9 failed: not changed");
    }
    {
        F s; s.support = NativeTagSupport::No;
        CHECK(s.link(20, false, &t) == R::Skipped && !t.changed, "N10 skipped: not changed");
    }
    {
        F s; s.holderSpool = 20; s.fail(F::Get, 20, -1);
        CHECK(s.link(20, false, &t) == R::Failed && !t.changed, "N11 target state unreadable: not changed");
    }
    {
        // A stale trace never leaks into the next call
        F s;
        s.link(20, false, &t);
        F s2; s2.support = NativeTagSupport::No;
        CHECK(s2.link(20, false, &t) == R::Skipped && !t.changed, "N12 trace reset per call");
    }
    {
        CHECK(tagRowIsKey("DEADBEEF0001", "de:ad:be:ef:00:01") && !tagRowIsKey("DEADBEEF0001", "DEADBEEF0002") &&
                  !tagRowIsKey("DEADBEEF0001", "zz") && !tagRowIsKey(nullptr, "DEADBEEF0001"),
              "N13 tag row match by canonical uid");
    }
}

// A Spoolman older than 0.27 sends no tags key. Everything must work as it
// did before #334: nfc_id only, and not one native tag request.
static void testPre027Server() {
    printf("-- pre-0.27 Spoolman (no tags key)\n");
    const char* list =
        "[{\"id\":3,\"archived\":false,\"extra\":{\"nfc_id\":\"\\\"11223344\\\"\"}},"
        "{\"id\":5,\"archived\":false,\"filament\":{\"id\":2,\"vendor\":{\"id\":1}},"
        "\"extra\":{\"nfc_id\":\"\\\"AABBCCDD\\\"\",\"tag_format\":\"\\\"ntag\\\"\"}},"
        "{\"id\":9,\"archived\":true,\"extra\":{\"nfc_id\":\"\\\"AABBCCDD\\\"\"}}]";
    WalkResult r = walk(list, "AABBCCDD");
    CHECK(r.ok && r.id == 5 && r.source == UidMatchSource::NfcId, "P1 nfc_id match on the active spool");
    CHECK(!r.tagsKeySeen && r.spools == 3 && r.shadowedCount == 0, "P1 no tags key, nothing shadowed");
    WalkResult miss = walk(list, "DEADBEEF");
    CHECK(miss.ok && miss.id == -1 && miss.source == UidMatchSource::None, "P2 unknown UID: clean not-found");

    NativeTagSupport support = nativeTagSupportAfterList(NativeTagSupport::Unknown, r.ok, r.spools, r.tagsKeySeen);
    CHECK(support == NativeTagSupport::No, "P3 support decided from the list: No");
    CHECK(nativeTagSupportAfterList(NativeTagSupport::Yes, r.ok, r.spools, r.tagsKeySeen) == NativeTagSupport::No,
          "P3 a server downgraded to 0.26 turns support off");

    FakeTagServer s;
    s.support = support;
    CHECK(s.link(5, false) == NativeTagResult::Skipped && s.requests() == 0, "P4 automatic link: no request");
    CHECK(s.link(5, true) == NativeTagResult::Skipped && s.requests() == 0, "P4 user move: no request");
    CHECK(!spoolmanVersionAtLeast("0.26.2", 0, 27, 0), "P5 an empty 0.26 server decided by /info: no");

    CHECK(spoolCandidateUsable(false, "\"AABBCCDD\"", 0, "AABBCCDD"), "P6 tier 2/3: own nfc_id usable as before");
    CHECK(!spoolCandidateUsable(false, "\"11223344\"", 0, "AABBCCDD"), "P6 tier 2/3: other nfc_id stale as before");
}

// A register path on a fake Spoolman: look the UID up, create on a clean
// not-found with extra.nfc_id set to the UID as sent, the way syncSpool,
// /api/register-uid and save-enrichment do.
struct FakeRegistry {
    struct Spool { int32_t id; char nfc[80]; };
    Spool spools[16];
    int count = 0;
    int fetches = 0;
    int creates = 0;

    bool fetch(SpoolUidMatcher& m) {
        fetches++;
        char json[2048];
        size_t n = (size_t)snprintf(json, sizeof(json), "[");
        for (int i = 0; i < count; i++) {
            n += (size_t)snprintf(json + n, sizeof(json) - n,
                                  "%s{\"id\":%ld,\"archived\":false,\"extra\":{\"nfc_id\":\"\\\"%s\\\"\"},\"tags\":[]}",
                                  i ? "," : "", (long)spools[i].id, spools[i].nfc);
        }
        snprintf(json + n, sizeof(json) - n, "]");
        const_buffer_stream stm((const uint8_t*)json, strlen(json));
        json_reader reader(stm);
        return walkSpoolListForUid(reader, m);
    }
    int32_t registerUid(const char* uid) {
        SpoolUidMatcher m;
        int r = lookupSpoolForUid(uid, m, [this](SpoolUidMatcher& mm) { return fetch(mm); });
        if (r != -1) return r;
        Spool& sp = spools[count++];
        sp.id = 100 + count;
        snprintf(sp.nfc, sizeof(sp.nfc), "%s", uid ? uid : "");
        creates++;
        return sp.id;
    }
};

static void testBadUid() {
    printf("-- a UID that does not normalize\n");
    const char* bad[] = {"", "XYZ", "DEADBEEG", "0x", "\"\"", "::", "AB CD!",
                         "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"};
    bool allRefused = true;
    for (const char* uid : bad) {
        FakeRegistry reg;
        for (int i = 0; i < 3; i++) {
            if (reg.registerUid(uid) != -2) allRefused = false;
        }
        if (reg.creates != 0 || reg.fetches != 0 || reg.count != 0) allRefused = false;
    }
    CHECK(allRefused, "B1 every bad UID is refused before the list is read, three calls, no spool created");
    {
        FakeRegistry reg;
        CHECK(reg.registerUid(nullptr) == -2 && reg.creates == 0 && reg.fetches == 0, "B1 null UID refused");
    }
    {
        // What made the duplicates: a spool stored under a bad UID can never
        // match it again, so each lookup was a clean not-found
        WalkResult r = walk("[{\"id\":5,\"archived\":false,\"extra\":{\"nfc_id\":\"\\\"XYZ\\\"\"}}]", "XYZ");
        CHECK(r.ok && r.id == -1, "B2 a stored bad nfc_id never matches its own UID");
        SpoolUidMatcher m;
        CHECK(!m.begin("XYZ") && !m.keyValid(), "B2 matcher reports the refused key");
    }
    {
        FakeRegistry reg;
        int32_t a = reg.registerUid("aa:bb:cc:dd");
        int32_t b = reg.registerUid("AABBCCDD");
        int32_t c = reg.registerUid("\"aabbccdd\"");
        CHECK(a > 0 && a == b && b == c && reg.creates == 1, "B3 a good UID in any spelling creates one spool");
    }
    {
        FakeRegistry reg;
        reg.registerUid("AABBCCDD");
        CHECK(reg.registerUid("XYZ") == -2 && reg.creates == 1 && reg.fetches == 1,
              "B4 a bad UID next to good spools: refused, no fetch, no create");
    }
    {
        char uid[17] = "de:ad:be:ef";
        CHECK(spoolmanCanonicalizeUid(uid, sizeof(uid)) && strcmp(uid, "DEADBEEF") == 0,
              "B5 canonicalize in place");
        char same[17] = "04A2B3C4D5E6F7";
        CHECK(spoolmanCanonicalizeUid(same, sizeof(same)) && strcmp(same, "04A2B3C4D5E6F7") == 0,
              "B5 a reader UID is already canonical");
        char junk[17] = "NOT-A-UID";
        CHECK(!spoolmanCanonicalizeUid(junk, sizeof(junk)) && strcmp(junk, "NOT-A-UID") == 0,
              "B5 bad UID refused, left untouched");
        CHECK(!spoolmanCanonicalizeUid(nullptr, 17), "B5 null refused");
    }
    CHECK(!spoolCandidateUsable(false, "", 0, "XYZ") && !spoolCandidateUsable(false, "\"\"", 0, ""),
          "B6 tier 2/3 never adopt a blank spool for a bad UID");
}

static void testSyncDecisions() {
    printf("-- pure helpers behind the user pick and the archive fallback\n");
    {
        PendingPick p;
        int32_t id; uint32_t age, gen;
        CHECK(takePendingPick(p, 1000, 120000, id, age, gen) == PickTake::None, "K1 takePendingPick: nothing armed");
        p.spoolId = 20; p.setAt = 1000;
        CHECK(takePendingPick(p, 5000, 120000, id, age, gen) == PickTake::Take && id == 20 && age == 4000 &&
              p.spoolId == -1, "K1 takePendingPick: fresh pick taken and cleared");
        p.spoolId = 20; p.setAt = 1000;
        CHECK(takePendingPick(p, 1000 + 120000, 120000, id, age, gen) == PickTake::Expired && id == 20 &&
              p.spoolId == -1, "K1 takePendingPick: expired pick cleared, not taken");
        p.spoolId = 20; p.setAt = 1000;          // old pick
        p.spoolId = 30; p.setAt = 200000;        // replaced as a unit
        CHECK(takePendingPick(p, 200500, 120000, id, age, gen) == PickTake::Take && id == 30 && age == 500,
              "K1 takePendingPick: a new pick is judged by its own time");
        p.spoolId = 20; p.setAt = 10; p.gen = 7;
        CHECK(takePendingPick(p, 20, 120000, id, age, gen) == PickTake::Take && gen == 7 && p.gen == 0,
              "K1 takePendingPick: reports the pick's number and clears it");
        p.spoolId = 20; p.setAt = 0xFFFFF000u;
        CHECK(takePendingPick(p, 0x00000100u, 120000, id, age, gen) == PickTake::Take,
              "K1 takePendingPick: millis() wrap");
    }
    using U = UserPickResult;
    {
        FakeTagServer s; s.holderSpool = 8;
        int stamps = 0; bool moved = false;
        U r = applyUserPick([&]() { stamps++; return false; },
                            [&]() { moved = true; return s.link(20, true); });
        CHECK(r == U::StampFailed && stamps == 1 && !moved && s.requests() == 0 && s.holderSpool == 8,
              "K2 applyUserPick + fake: stamp fails, native tag never touched");
    }
    {
        FakeTagServer s; s.holderSpool = 8;
        int stamps = 0, postsAtStamp = -1;
        U r = applyUserPick([&]() { stamps++; postsAtStamp = s.posts; return true; },
                            [&]() { return s.link(20, true); });
        CHECK(r == U::Linked && stamps == 1 && postsAtStamp == 0 && s.holderSpool == 20,
              "K3 applyUserPick + fake: stamp before the native move, then the move lands");
    }
    {
        FakeTagServer s; s.holderSpool = 8; s.fail(FakeTagServer::Del, 8, 500);
        U r = applyUserPick([]() { return true; }, [&]() { return s.link(20, true); });
        CHECK(r == U::TagNotMoved && s.holderSpool == 8, "K4 applyUserPick + fake: move fails, holder keeps the tag");
    }
    {
        FakeTagServer s; s.fail(FakeTagServer::Post, 20, -11, true);
        U r = applyUserPick([]() { return true; }, [&]() { return s.link(20, true); });
        CHECK(r == U::TagNotMoved && s.holderSpool == 20, "K5 applyUserPick + fake: lost reply reads as not moved");
        r = applyUserPick([]() { return true; }, [&]() { return s.link(20, true); });
        CHECK(r == U::Linked, "K5 applyUserPick + fake: picking again finds it linked");
    }
    {
        FakeTagServer s; s.support = NativeTagSupport::No;
        U r = applyUserPick([]() { return true; }, [&]() { return s.link(20, true); });
        CHECK(r == U::Linked && s.requests() == 0, "K6 applyUserPick + fake: no native tags, the stamp is the link");
    }
    using A = ArchiveOutcome;
    CHECK(archiveOutcome(true, -1) == A::Archived, "K7 archiveOutcome: PATCH ok -> Archived");
    CHECK(archiveOutcome(false, 1) == A::Archived, "K7 archiveOutcome: PATCH failed, re-read archived -> Archived");
    CHECK(archiveOutcome(false, 0) == A::StillActive, "K7 archiveOutcome: PATCH failed, re-read active -> StillActive");
    CHECK(archiveOutcome(false, -1) == A::Unknown, "K7 archiveOutcome: PATCH failed, unreadable -> Unknown");
}

static void testPickPhase() {
    printf("-- pickPhase: which pick the link UI reports\n");
    using Ph = PickPhase;
    CHECK(pickPhase(false, false, 0, 0, 0, false) == Ph::Idle, "G1 nothing ever set: idle");
    CHECK(pickPhase(true, true, 1, 0, 0, false) == Ph::Armed, "G2 waiting inside the window: armed");
    CHECK(pickPhase(true, false, 1, 0, 0, false) == Ph::Expired, "G2 waiting past the window: expired");
    CHECK(pickPhase(false, false, 1, 1, 0, false) == Ph::Linking, "G3 taken, no result yet: linking");
    CHECK(pickPhase(false, false, 1, 1, 1, true) == Ph::Done, "G3 result for this pick: done");
    // The finding: pick 1 succeeded, the same spool is picked again (2)
    CHECK(pickPhase(true, true, 2, 1, 1, true) == Ph::Armed, "G4 second pick armed: armed, not pick 1's result");
    CHECK(pickPhase(false, false, 2, 2, 1, true) == Ph::Linking,
          "G4 second pick taken: linking, pick 1's success is not reported");
    CHECK(pickPhase(false, false, 2, 2, 2, true) == Ph::Done, "G4 second pick's own result: done");
    CHECK(pickPhase(false, false, 2, 1, 1, true) == Ph::Idle, "G5 second pick expired unused: idle, not pick 1's result");
    CHECK(pickPhase(false, false, 1, 1, 1, false) == Ph::Idle, "G6 stale result: idle");
    CHECK(nextPickGen(0) == 1 && nextPickGen(41) == 42 && nextPickGen(0xFFFFFFFFu) == 1,
          "G7 nextPickGen never returns 0, also across a wrap");
}

static void testStoredFormat() {
    printf("-- stored tag format kept across a move and a restore (F3)\n");
    char out[NATIVE_TAG_FORMAT_BUF];
    strcpy(out, "x");
    CHECK(storedTagFormatFor("DEADBEEF0001", "de:ad:be:ef:00:01", "openprinttag", out, sizeof(out)) &&
          strcmp(out, "openprinttag") == 0, "F3 format of this uid's row is read");
    strcpy(out, "x");
    CHECK(!storedTagFormatFor("DEADBEEF0001", "11223344", "openprinttag", out, sizeof(out)) && strcmp(out, "x") == 0,
          "F3 another uid's row is ignored");
    CHECK(!storedTagFormatFor("DEADBEEF0001", "DEADBEEF0001", "", out, sizeof(out)), "F3 empty format is unknown");
    CHECK(storedTagFormatFor("DEADBEEF0001", "DEADBEEF0001", "custom.v2", out, sizeof(out)) &&
          strcmp(out, "custom.v2") == 0, "F3 any format Spoolman stores is read (custom.v2)");
    CHECK(storedTagFormatFor("DEADBEEF0001", "DEADBEEF0001", "my \"tag\" \\ 2", out, sizeof(out)) &&
          strcmp(out, "my \"tag\" \\ 2") == 0, "F3 quote and backslash are read as they are");
    CHECK(storedTagFormatFor("DEADBEEF0001", "DEADBEEF0001", "bad\tfmt", out, sizeof(out)) &&
          strcmp(out, "bad\tfmt") == 0, "F3 a control character is read as it is (Spoolman stores it)");
    char fmt[200];
    memset(fmt, 'a', 32); fmt[32] = '\0';
    CHECK(storedTagFormatFor("DEADBEEF0001", "DEADBEEF0001", fmt, out, sizeof(out)), "F3 32 chars (Spoolman max) fit");
    memset(fmt, 'a', 33); fmt[33] = '\0';
    CHECK(!storedTagFormatFor("DEADBEEF0001", "DEADBEEF0001", fmt, out, sizeof(out)), "F3 33 chars: unknown, never cut");
    fmt[0] = '\0';
    for (int i = 0; i < 32; i++) strcat(fmt, "\xF0\x9F\x8F\xB7");  // 32 four-byte characters
    CHECK(storedTagFormatFor("DEADBEEF0001", "DEADBEEF0001", fmt, out, sizeof(out)) && strlen(out) == 128,
          "F3 32 characters counted as characters, not bytes");
    strcat(fmt, "a");
    CHECK(!storedTagFormatFor("DEADBEEF0001", "DEADBEEF0001", fmt, out, sizeof(out)), "F3 33 characters: unknown");
    char small[8];
    CHECK(!storedTagFormatFor("DEADBEEF0001", "DEADBEEF0001", "openprinttag", small, sizeof(small)),
          "F3 a format that does not fit the buffer: unknown, never cut");

    char body[288];
    CHECK(nativeTagBody(body, sizeof(body), "DEADBEEF0001", "my \"tag\" \\ 2") &&
          strcmp(body, "{\"uid\":\"DEADBEEF0001\",\"format\":\"my \\\"tag\\\" \\\\ 2\"}") == 0,
          "F3 body escapes quote and backslash");
    CHECK(nativeTagBody(body, sizeof(body), "DEADBEEF0001", "bad\n\x01" "fmt") &&
          strcmp(body, "{\"uid\":\"DEADBEEF0001\",\"format\":\"bad\\u000a\\u0001fmt\"}") == 0,
          "F3 body escapes control characters as \\u00XX");
    char ctl[40];
    memset(ctl, '\t', 32); ctl[32] = '\0';
    CHECK(!nativeTagBody(body, 30, "DEADBEEF0001", "openprinttag"), "F3 body that does not fit is refused");
    char uid64[65];
    memset(uid64, 'A', 64); uid64[64] = '\0';
    char worst[40];
    memset(worst, '"', 32); worst[32] = '\0';
    CHECK(nativeTagBody(body, sizeof(body), uid64, worst), "F3 64-char uid with 32 escaped quotes fits");
    CHECK(nativeTagBody(body, sizeof(body), uid64, ctl), "F3 64-char uid with 32 control characters fits");
    CHECK(nativeTagBody(body, sizeof(body), uid64, out), "F3 64-char uid with 128-byte format fits");

    using R = NativeTagResult;
    using F = FakeTagServer;
    char got[64];
    {
        F s; s.holderSpool = 8; strcpy(s.format, "openprinttag"); s.linkFormat = nullptr;
        R r = s.link(20, true);
        F::bodyFormat(s.bodies[1], got, sizeof(got));
        CHECK(r == R::Linked && s.holderSpool == 20 && s.bodySpool[1] == 20 && strcmp(got, "openprinttag") == 0 &&
              strcmp(s.format, "openprinttag") == 0, "F3 move with no known format carries the holder's format");
        CHECK(strcmp(s.bodies[0], "{\"uid\":\"DEADBEEF0001\"}") == 0, "F3 the first link POST still has no format");
    }
    {
        F s; s.holderSpool = 8; strcpy(s.format, "openprinttag"); s.linkFormat = "tigertag";
        R r = s.link(20, true);
        CHECK(r == R::Linked && strcmp(s.format, "tigertag") == 0, "F3 a known target format wins on the move");
    }
    {
        F s; s.holderSpool = 8; strcpy(s.format, "openprinttag"); s.linkFormat = "tigertag";
        s.passFirstPost(20);
        s.fail(F::Post, 20, 500);
        NativeTagTrace t;
        R r = s.link(20, true, &t);
        F::bodyFormat(s.bodies[2], got, sizeof(got));
        CHECK(r == R::Failed && s.holderSpool == 8 && s.bodySpool[2] == 8 && strcmp(got, "openprinttag") == 0 &&
              strcmp(s.format, "openprinttag") == 0 && strcmp(t.step, "move failed, restored") == 0,
              "F3 restore carries the holder's format, not the target's");
    }
    {
        F s; s.holderSpool = 8; s.archived[8] = true; strcpy(s.format, "openprinttag"); s.linkFormat = nullptr;
        R r = s.link(20, false);
        CHECK(r == R::Linked && strcmp(s.format, "openprinttag") == 0, "F3 archived holder: format follows the tag");
    }
    {
        F s; s.holderSpool = 8; strcpy(s.format, "custom \"v2\""); s.linkFormat = nullptr;
        R r = s.link(20, true);
        CHECK(r == R::Linked && strcmp(s.format, "custom \"v2\"") == 0,
              "F3 holder format with quotes survives the move, escaped and read back");
    }
    {
        F s; s.holderSpool = 8; strcpy(s.format, "bad\tfmt"); s.linkFormat = nullptr;
        R r = s.link(20, true);
        CHECK(r == R::Linked && strcmp(s.bodies[1], "{\"uid\":\"DEADBEEF0001\",\"format\":\"bad\\u0009fmt\"}") == 0,
              "F3 holder format with a control character: move sends it escaped");
    }
    {
        F s; s.holderSpool = 8; s.linkFormat = nullptr;
        s.passFirstPost(20);
        s.fail(F::Post, 20, 500);
        R r = s.link(20, true);
        CHECK(r == R::Failed && s.holderSpool == 8 && strcmp(s.bodies[1], "{\"uid\":\"DEADBEEF0001\"}") == 0 &&
              strcmp(s.bodies[2], "{\"uid\":\"DEADBEEF0001\"}") == 0,
              "F3 holder with no format: move and restore have no format key");
    }
    {
        F s; s.holderSpool = 20; strcpy(s.format, "openprinttag"); s.linkFormat = nullptr;
        CHECK(s.link(20, true) == R::Linked && s.posts == 1 && s.dels == 0 && s.gets == 1 &&
              strcmp(s.format, "openprinttag") == 0,
              "F3 holder is the target, unknown format: linked, stored format kept");
    }
    {
        F s; s.holderSpool = 20; strcpy(s.format, "openprinttag"); s.linkFormat = "tigertag";
        CHECK(s.link(20, true) == R::Linked && s.posts == 1 && s.dels == 0 && strcmp(s.format, "tigertag") == 0,
              "F3 holder is the target, known format: linked, format updated");
    }
    {
        F s; s.holderFilament = 9; s.linkFormat = nullptr;
        CHECK(s.link(20, true) == R::LeftAlone && s.dels == 0 && s.gets == 1,
              "F3 filament holder: left alone, only the target is read");
    }
}

static void testClockAndBody() {
    printf("-- elapsedSince and the link body bound\n");
    CHECK(elapsedSince(1000, 1001) == 0, "C1 a time stamped after now reads as age 0, not expired");
    CHECK(elapsedSince(5000, 1000) == 4000, "C1 ordinary age");
    CHECK(elapsedSince(0x00000100u, 0xFFFFFF00u) == 0x200, "C1 age across a millis() wrap");
    NativeTagTrace t;
    int posts = 0;
    char longFormat[300];
    memset(longFormat, 'x', sizeof(longFormat) - 1);
    longFormat[sizeof(longFormat) - 1] = '\0';
    NativeTagResult r = linkNativeTag(
        20, "DEADBEEF0001", longFormat, false, []() { return NativeTagSupport::Yes; },
        [&](int32_t, const char*, char*, size_t) { posts++; return 201; },
        [](int32_t, const char*) { return 204; }, [](int32_t, const char*, char*, size_t, bool*) { return 0; }, t);
    CHECK(r == NativeTagResult::Failed && posts == 0 && strcmp(t.step, "body too long") == 0,
          "C2 a link body that does not fit is never sent cut short");

    // F2: a known format is sent; an unknown one is left out of the POSTs.
    // The holder here reports no stored format, so the move and the restore
    // carry none either (F3 covers a holder that has one).
    char bodies[4][128] = {};
    int n = 0;
    auto record = [&](int32_t sp, const char* body, char* conflict, size_t size) {
        if (n < 4) snprintf(bodies[n++], sizeof(bodies[0]), "%s", body);
        if (sp == 20) { snprintf(conflict, size, "{\"spool_id\":8,\"filament_id\":null}"); return 409; }
        return 500;
    };
    r = linkNativeTag(20, "DEADBEEF0001", nativeTagFormat("OpenPrintTag"), true,
                      []() { return NativeTagSupport::Yes; }, record,
                      [](int32_t, const char*) { return 204; }, [](int32_t, const char*, char*, size_t, bool*) { return 0; }, t);
    CHECK(n >= 1 && strcmp(bodies[0], "{\"uid\":\"DEADBEEF0001\",\"format\":\"openprinttag\"}") == 0,
          "F2 known format is sent");
    n = 0;
    r = linkNativeTag(20, "DEADBEEF0001", nativeTagFormat(""), true,
                      []() { return NativeTagSupport::Yes; }, record,
                      [](int32_t, const char*) { return 204; }, [](int32_t, const char*, char*, size_t, bool*) { return 0; }, t);
    bool allBare = n == 3;
    for (int i = 0; i < n; i++) allBare = allBare && strcmp(bodies[i], "{\"uid\":\"DEADBEEF0001\"}") == 0;
    CHECK(allBare, "F2 unknown format: link, move and restore POSTs all carry no format");
}

int main() {
    printf("=== Spoolman native tag tests ===\n");
    testNormalize();
    testResolver();
    testSupport();
    testLinkDecisions();
    testCandidate();
    testTruncatedValues();
    testSmallBodies();
    testLinkFlow();
    testPre027Server();
    testBadUid();
    testSyncDecisions();
    testPickPhase();
    testStoredFormat();
    testClockAndBody();
    printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "ALL PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
