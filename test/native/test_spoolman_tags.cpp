// Spoolman native NFC tags (#334): UID normalization, the winner rule shared
// with the middleware (spoolsense_middleware#126), the streamed spool-list
// walker, support detection, and the tag-link decisions.
#include "../../src/SpoolmanTags.h"
#include "../../src/SpoolListWalker.h"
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
    CHECK(strcmp(nativeTagFormat(""), "ntag") == 0, "empty format -> ntag");
    CHECK(strcmp(nativeTagFormat("NFC+"), "ntag") == 0, "NFC+ -> ntag");
    CHECK(strcmp(nativeTagFormat(nullptr), "ntag") == 0, "null format -> ntag");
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

int main() {
    printf("=== Spoolman native tag tests ===\n");
    testNormalize();
    testResolver();
    testSupport();
    testLinkDecisions();
    testCandidate();
    testSmallBodies();
    printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "ALL PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
