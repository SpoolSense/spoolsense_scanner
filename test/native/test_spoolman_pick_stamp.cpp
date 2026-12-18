// The stamp of a user pick (#334, #218): what buildPickStamp sends, refuses
// and never half-builds, run against the real JSON library. Built only where a
// PlatformIO build has fetched ArduinoJson (see the Makefile).
#include "SpoolmanPickStamp.h"
#include "SpoolmanTags.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

// Lets `budget` allocations through, then fails every one.
struct FailingAllocator : ArduinoJson::Allocator {
    int budget;
    explicit FailingAllocator(int b) : budget(b) {}
    void* allocate(size_t n) override { return budget-- > 0 ? malloc(n) : nullptr; }
    void deallocate(void* p) override { free(p); }
    void* reallocate(void* p, size_t n) override { return budget-- > 0 ? realloc(p, n) : nullptr; }
};

static const char* ACTIVE =
    "{\"id\":20,\"archived\":false,\"remaining_weight\":800,"
    "\"extra\":{\"tag_format\":\"\\\"ntag\\\"\",\"spoolsense_lane\":\"\\\"2\\\"\","
    "\"note\":\"\\\"a long middleware note that has to survive the stamp untouched\\\"\"}}";
static const char* ARCHIVED = "{\"id\":20,\"archived\":true,\"extra\":{\"tag_format\":\"\\\"ntag\\\"\"}}";

static PickStampBuild build(const char* json, JsonDocument& patch, bool readOk = true) {
    return buildPickStamp(readOk, json, json ? strlen(json) : 0, "04A2B3C4", patch);
}

// A patch that would leave the pick unprotected or wipe an extra.
static bool complete(JsonDocument& patch) {
    JsonObject e = patch["extra"];
    return e["nfc_id"] == "\"04A2B3C4\"" && e["nfc_link"] == "\"user\"" && e["tag_format"] == "\"ntag\"" &&
           e["spoolsense_lane"] == "\"2\"" && e["note"].is<const char*>() && e.size() == 5;
}

// Takes every byte but one, and says it took them all: ArduinoJson's String
// writer behaves like this when one append fails.
struct LossyOut {
    std::string s;
    size_t dropAt;
    size_t seen = 0;
    explicit LossyOut(size_t d) : dropAt(d) {}
    size_t write(uint8_t c) { if (seen++ != dropAt) s += static_cast<char>(c); return 1; }
    size_t write(const uint8_t* b, size_t n) { for (size_t i = 0; i < n; i++) write(b[i]); return n; }
    size_t length() const { return s.size(); }
};

static void testWholeBody() {
    CHECK(serializedWhole(42, 42) && !serializedWhole(41, 42) && !serializedWhole(0, 0),
          "T6 serializedWhole: exact length only, never empty");
    JsonDocument patch;
    build(ACTIVE, patch);
    std::string body;
    CHECK(serializeWhole(patch, body) && body.find("\"nfc_link\":\"\\\"user\\\"\"") != std::string::npos,
          "T6 serializeWhole: a whole body passes");
    const size_t len = measureJson(patch);
    const size_t at = body.find("user");
    LossyOut lossy(at);
    CHECK(!serializeWhole(patch, lossy) && lossy.s.find("\\\"ser\\\"") != std::string::npos,
          "T6 serializeWhole: a dropped byte (\"user\" -> \"ser\") is refused");
    bool allRefused = true;
    for (size_t i = 0; i < len; i++) {
        LossyOut l(i);
        if (serializeWhole(patch, l)) allRefused = false;
    }
    CHECK(allRefused, "T6 serializeWhole: a byte dropped anywhere is refused");
}

int main() {
    printf("=== Spoolman pick stamp tests ===\n");
    {
        JsonDocument patch;
        CHECK(build(ACTIVE, patch) == PickStampBuild::Ok && complete(patch),
              "T1 active spool: nfc_id and nfc_link set, every other extra carried");
    }
    {
        JsonDocument patch;
        CHECK(build("{\"id\":20,\"archived\":false}", patch) == PickStampBuild::Ok &&
              patch["extra"].size() == 2, "T1 spool without extras: just the two keys");
    }
    {
        JsonDocument patch;
        CHECK(build(ACTIVE, patch, false) == PickStampBuild::Unreadable && patch.isNull(),
              "T2 GET failed: unreadable, nothing to send");
        CHECK(build("{\"id\":20,\"archived\":fal", patch) == PickStampBuild::Unreadable && patch.isNull(),
              "T2 truncated body: unreadable, nothing to send");
        CHECK(build("{\"id\":20,\"extra\":{}}", patch) == PickStampBuild::Unreadable,
              "T2 body without archived: unreadable");
        CHECK(build("{\"id\":20,\"archived\":false,\"extra\":\"x\"}", patch) == PickStampBuild::Unreadable,
              "T2 extra not an object: unreadable");
        CHECK(build(nullptr, patch) == PickStampBuild::Unreadable, "T2 no body: unreadable");
    }
    {
        JsonDocument patch;
        CHECK(build(ARCHIVED, patch) == PickStampBuild::Archived && patch.isNull(),
              "T3 archived spool: refused, nothing to send");
    }
    {
        // Every allocation failure point while building the patch: either
        // refused, or complete. Never a 200-able patch missing nfc_link.
        bool neverPartial = true, sawRefusal = false, sawOk = false;
        for (int budget = 0; budget < 64; budget++) {
            FailingAllocator alloc(budget);
            JsonDocument patch(&alloc);
            PickStampBuild r = build(ACTIVE, patch);
            if (r == PickStampBuild::TooLarge) sawRefusal = true;
            else if (r == PickStampBuild::Ok && complete(patch)) sawOk = true;
            else if (r != PickStampBuild::Unreadable) neverPartial = false;
        }
        CHECK(neverPartial && sawRefusal && sawOk,
              "T4 forced allocation failure at every point: too large or complete, never partial");
    }

    // An archived pick is refused by the stamp, before the native move, so
    // it fails the same with and without native tag support.
    for (int supported = 0; supported < 2; supported++) {
        int moves = 0;
        JsonDocument patch;
        UserPickResult r = applyUserPick(
            [&]() { return build(ARCHIVED, patch) == PickStampBuild::Ok; },
            [&]() { moves++; return supported ? NativeTagResult::Linked : NativeTagResult::Skipped; });
        CHECK(r == UserPickResult::StampFailed && moves == 0,
              supported ? "T5 archived pick, native tags: refused, no move"
                        : "T5 archived pick, no native tags: refused, no move");
    }
    {
        int moves = 0;
        JsonDocument patch;
        UserPickResult r = applyUserPick([&]() { return build(ACTIVE, patch) == PickStampBuild::Ok; },
                                         [&]() { moves++; return NativeTagResult::Skipped; });
        CHECK(r == UserPickResult::Linked && moves == 1, "T5 active pick, no native tags: stamped and linked");
    }

    testWholeBody();

    printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "ALL PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
