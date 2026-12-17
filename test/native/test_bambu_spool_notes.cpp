// Native tests for BambuSpoolNotes (issue #389): what the scanner remembers
// about the spools that are linked to printer trays.
#include "../../src/BambuSpoolNotes.h"

#include <cstdio>
#include <cstring>

static int failures = 0;

#define CHECK(cond, name)                          \
    do {                                           \
        if (cond) {                                \
            printf("  PASS %s\n", name);           \
        } else {                                   \
            printf("  FAIL %s (line %d)\n", name, __LINE__); \
            failures++;                            \
        }                                          \
    } while (0)

static void testSetAndFind() {
    BambuSpoolNotes notes;
    CHECK(notes.count() == 0 && notes.find("04AA") == nullptr, "an empty table knows no spool");
    CHECK(notes.set("04AA", "PLA", 812), "a spool is added");
    const BambuSpoolNote* note = notes.find("04AA");
    CHECK(note && strcmp(note->type, "PLA") == 0 && note->gramsLeft == 812, "and found with its type and grams");
    CHECK(notes.set("04AA", "PETG", 500) && notes.count() == 1, "the same spool again replaces its note");
    CHECK(strcmp(notes.find("04AA")->type, "PETG") == 0 && notes.find("04AA")->gramsLeft == 500, "with the new values");
    CHECK(notes.set("04BB", nullptr, -5) && notes.find("04BB")->type[0] == '\0', "a missing type is an empty type");
    CHECK(notes.find("04BB")->gramsLeft == BambuSpoolNote::GRAMS_UNKNOWN, "negative grams are unknown grams");
    CHECK(notes.set("04CC", "A-MATERIAL-NAME-THAT-IS-LONG", 1) && strlen(notes.find("04CC")->type) == 15,
          "a long type is cut to fit and stays terminated");
    CHECK(!notes.set("", "PLA", 1) && !notes.set(nullptr, "PLA", 1), "an empty or missing uid is refused");
    CHECK(!notes.set("0123456789ABCDEF0", "PLA", 1), "a uid of 17 characters is refused");
    CHECK(notes.set("0123456789ABCDEF", "PLA", 1), "a uid of 16 characters is taken");
    CHECK(notes.find("04A") == nullptr && notes.find("04AAA") == nullptr, "a uid must match whole");
    CHECK(notes.note(0) && strcmp(notes.note(0)->uid, "04AA") == 0 && notes.note(notes.count()) == nullptr,
          "notes are read by index, in the order they were added");
}

static void testGrams() {
    BambuSpoolNotes notes;
    notes.set("04AA", "PLA", 812);
    notes.set("04BB", "PLA", BambuSpoolNote::GRAMS_UNKNOWN);
    CHECK(notes.setGrams("04AA", 800) && notes.find("04AA")->gramsLeft == 800, "new grams are taken");
    CHECK(!notes.setGrams("04AA", 800), "the same grams change nothing");
    CHECK(!notes.setGrams("04ZZ", 10), "an unknown spool changes nothing");
    CHECK(notes.setGrams("04AA", -3) && notes.find("04AA")->gramsLeft == BambuSpoolNote::GRAMS_UNKNOWN,
          "negative grams become unknown");
    notes.setGrams("04AA", 100);
    CHECK(notes.use("04AA", 12.3f) && notes.find("04AA")->gramsLeft == 88, "use takes grams off and rounds");
    CHECK(!notes.use("04AA", 0.2f) && notes.find("04AA")->gramsLeft == 88, "a use that rounds to nothing changes nothing");
    CHECK(notes.use("04AA", 500.0f) && notes.find("04AA")->gramsLeft == 0, "use never goes below zero");
    CHECK(!notes.use("04AA", 5.0f), "an empty spool stays at zero");
    CHECK(!notes.use("04BB", 5.0f) && notes.find("04BB")->gramsLeft == BambuSpoolNote::GRAMS_UNKNOWN,
          "use leaves unknown grams unknown");
    CHECK(!notes.use("04ZZ", 5.0f), "use on an unknown spool changes nothing");
    notes.setGrams("04AA", 50);
    CHECK(!notes.use("04AA", 0.0f) && !notes.use("04AA", -4.0f) && notes.find("04AA")->gramsLeft == 50,
          "zero or negative use changes nothing");
}

static void testColor() {
    BambuSpoolNotes notes;
    const uint8_t red[3] = {0xDE, 0x43, 0x43};
    const uint8_t black[3] = {0x12, 0x11, 0x11};
    notes.set("04AA", "PLA", 1);
    CHECK(!notes.find("04AA")->hasColor, "a spool set without a colour has none");
    CHECK(notes.setColor("04AA", red) && notes.find("04AA")->hasColor && notes.find("04AA")->color[0] == 0xDE,
          "a colour can be added later");
    CHECK(!notes.setColor("04AA", red), "the same colour again changes nothing");
    CHECK(notes.setColor("04AA", black) && notes.find("04AA")->color[0] == 0x12, "a new colour replaces the old");
    CHECK(!notes.setColor("04ZZ", red) && !notes.setColor("04AA", nullptr), "an unknown spool or no colour changes nothing");
    CHECK(notes.set("04AA", "PETG", 5, red) && notes.find("04AA")->color[1] == 0x43, "set takes a colour");
    CHECK(notes.set("04AA", "PETG", 5) && !notes.find("04AA")->hasColor, "set without one clears it");
}

static void testSetType() {
    BambuSpoolNotes notes;
    const uint8_t red[3] = {200, 10, 10};
    notes.set("04AA", "", 700, red);
    CHECK(notes.setType("04AA", "PLA"), "a material is filled in");
    const BambuSpoolNote* note = notes.find("04AA");
    CHECK(strcmp(note->type, "PLA") == 0 && note->gramsLeft == 700 && note->hasColor &&
              memcmp(note->color, red, sizeof(red)) == 0,
          "and the grams and the colour stay");
    CHECK(!notes.setType("04AA", "PLA") && !notes.setType("04BB", "PLA") && !notes.setType("04AA", nullptr),
          "the same material, an unknown spool or no material change nothing");
}

static void testVersionOne() {
    // A table as version 1 stored it: uid, type, grams, no colour.
    uint8_t v1[2 + 2 * 37] = {1, 2};
    memcpy(v1 + 2, "04AA", 5);
    memcpy(v1 + 2 + 17, "PC-ABS", 7);
    v1[2 + 33] = 0xD3;  // 723 g
    v1[2 + 34] = 0x02;
    memcpy(v1 + 2 + 37, "04BB", 5);
    memset(v1 + 2 + 37 + 33, 0xFF, 4);  // unknown grams
    BambuSpoolNotes notes;
    CHECK(notes.load(v1, sizeof(v1)) && notes.count() == 2, "a version 1 table still loads");
    CHECK(strcmp(notes.find("04AA")->type, "PC-ABS") == 0 && notes.find("04AA")->gramsLeft == 723 &&
              !notes.find("04AA")->hasColor,
          "with its type and grams, and no colour");
    CHECK(notes.find("04BB")->gramsLeft == BambuSpoolNote::GRAMS_UNKNOWN, "and unknown grams stay unknown");
    CHECK(!notes.load(v1, sizeof(v1) - 1) && notes.count() == 0, "a version 1 table of the wrong size is refused");
    uint8_t again[BambuSpoolNotes::MAX_BLOB_SIZE];
    notes.load(v1, sizeof(v1));
    CHECK(notes.save(again, sizeof(again)) == 2 + 2 * 41 && again[0] == 2, "and it is saved back as version 2");
}

static void testPruneAndFull() {
    BambuSpoolNotes notes;
    notes.set("04AA", "PLA", 1);
    notes.set("04BB", "PETG", 2);
    notes.set("04CC", "ABS", 3);
    CHECK(!notes.prune([](const char*) { return true; }) && notes.count() == 3, "keeping all changes nothing");
    CHECK(notes.prune([](const char* uid) { return strcmp(uid, "04BB") != 0; }) && notes.count() == 2,
          "a note that is not wanted goes");
    CHECK(notes.find("04BB") == nullptr && notes.find("04AA") && notes.find("04CC")->gramsLeft == 3,
          "and the others stay whole");
    CHECK(strcmp(notes.note(1)->uid, "04CC") == 0 && strcmp(notes.note(1)->type, "ABS") == 0, "and close the gap");
    CHECK(notes.prune([](const char*) { return false; }) && notes.count() == 0, "keeping none empties the table");
    CHECK(notes.set("05", nullptr, 7) && notes.find("05") && notes.find("05")->type[0] == '\0',
          "a slot that held a longer note is cleared before it is used again");
    notes.prune([](const char*) { return false; });

    char uid[8];
    for (size_t i = 0; i < BambuSpoolNotes::MAX_NOTES; i++) {
        snprintf(uid, sizeof(uid), "04%02X", static_cast<unsigned>(i));
        notes.set(uid, "PLA", static_cast<int32_t>(i));
    }
    CHECK(notes.count() == BambuSpoolNotes::MAX_NOTES, "the table takes 16 spools");
    CHECK(!notes.set("04FF", "PLA", 1) && notes.count() == BambuSpoolNotes::MAX_NOTES && notes.find("04FF") == nullptr,
          "a 17th is refused and nothing is overwritten");
    CHECK(notes.set("0403", "PETG", 9) && notes.find("0403")->gramsLeft == 9, "a known spool is still updated when full");
}

static void testBlob() {
    BambuSpoolNotes notes;
    uint8_t blob[BambuSpoolNotes::MAX_BLOB_SIZE];
    CHECK(notes.save(blob, sizeof(blob)) == 2 && blob[0] == 2 && blob[1] == 0, "an empty table saves as two bytes");
    notes.set("04AA", "PLA", 812);
    const uint8_t teal[3] = {0x12, 0x99, 0x34};
    notes.set("04BB", "", BambuSpoolNote::GRAMS_UNKNOWN, teal);
    const size_t size = notes.save(blob, sizeof(blob));
    CHECK(size == 2 + 2 * 41 && notes.blobSize() == size, "each note takes 41 bytes");
    CHECK(blob[2 + 17 + 16] == 0x2C && blob[2 + 17 + 16 + 1] == 0x03 && blob[2 + 17 + 16 + 2] == 0,
          "grams are stored low byte first");
    CHECK(notes.save(blob, size - 1) == 0 && notes.save(nullptr, 600) == 0, "a small or missing buffer saves nothing");

    BambuSpoolNotes back;
    CHECK(back.load(blob, size) && back.count() == 2, "a saved table loads");
    CHECK(!back.find("04AA")->hasColor && back.find("04BB")->hasColor && back.find("04BB")->color[0] == 0x12 &&
              back.find("04BB")->color[2] == 0x34,
          "with each spool's colour or its lack");
    CHECK(back.find("04AA") && strcmp(back.find("04AA")->type, "PLA") == 0 && back.find("04AA")->gramsLeft == 812,
          "with its values");
    CHECK(back.find("04BB")->gramsLeft == BambuSpoolNote::GRAMS_UNKNOWN, "and its unknown grams");
    uint8_t again[BambuSpoolNotes::MAX_BLOB_SIZE];
    CHECK(back.save(again, sizeof(again)) == size && memcmp(again, blob, size) == 0, "and saves to the same bytes");

    uint8_t bad[BambuSpoolNotes::MAX_BLOB_SIZE];
    auto refused = [&](const char* name) {
        BambuSpoolNotes target;
        target.set("04EE", "PLA", 1);
        CHECK(!target.load(bad, size) && target.count() == 0, name);
    };
    memcpy(bad, blob, size); bad[0] = 3; refused("a wrong version is refused and leaves an empty table");
    memcpy(bad, blob, size); bad[0] = 1; refused("a version 1 header on a version 2 body is refused");
    memcpy(bad, blob, size); bad[1] = 3; refused("a count that does not match the size is refused");
    memcpy(bad, blob, size); bad[1] = 17; refused("a count over the limit is refused");
    memcpy(bad, blob, size); memset(bad + 2, 'A', 17); refused("a uid without an end is refused");
    memcpy(bad, blob, size); bad[2] = 0; refused("an empty uid is refused");
    memcpy(bad, blob, size); memset(bad + 2 + 17, 'P', 16); refused("a type without an end is refused");
    memcpy(bad, blob, size); memcpy(bad + 2 + 41, "04AA", 5); refused("the same spool twice is refused");
    memcpy(bad, blob, size); bad[2 + 17 + 16] = 0xFE; bad[2 + 17 + 16 + 1] = 0xFF; bad[2 + 17 + 16 + 2] = 0xFF;
    bad[2 + 17 + 16 + 3] = 0xFF; refused("grams below unknown are refused");
    uint8_t big[2 + 17 * 41] = {};
    big[0] = 2;
    big[1] = 17;
    for (size_t i = 0; i < 17; i++) snprintf(reinterpret_cast<char*>(big + 2 + i * 41), 17, "04%02X", static_cast<unsigned>(i));
    BambuSpoolNotes full;
    CHECK(!full.load(big, sizeof(big)) && full.count() == 0, "a well formed blob of 17 notes is refused");
    big[1] = 16;
    CHECK(full.load(big, sizeof(big) - 41) && full.count() == 16, "and one of 16 notes loads");
    memcpy(bad, blob, size); bad[2 + 41 + 37] = 2; refused("a colour flag other than 0 or 1 is refused");
    memcpy(bad, blob, size); bad[2 + 37 + 1] = 5; refused("a colour without its flag is refused");
    BambuSpoolNotes target;
    CHECK(!target.load(blob, size - 1) && !target.load(blob, size + 1) && !target.load(blob, 1) && !target.load(nullptr, size),
          "a wrong size or no buffer is refused");
}

int main() {
    printf("=== BambuSpoolNotes ===\n");
    testSetAndFind();
    testGrams();
    testColor();
    testSetType();
    testVersionOne();
    testPruneAndFull();
    testBlob();
    if (failures == 0) {
        printf("ALL PASSED (0 failures)\n");
        return 0;
    }
    printf("FAILED (%d failures)\n", failures);
    return 1;
}
