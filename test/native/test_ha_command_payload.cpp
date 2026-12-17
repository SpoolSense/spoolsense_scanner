// Home Assistant command payload parsing (write_tag / update_remaining):
// top-level fields only, typed numbers, empty strings count as absent.
#include <string>
#include "HACommandPayload.h"
#include "test_helpers.h"

// A rejected payload must leave no field behind, not even one read before the
// error or left over from an earlier command, so the caller cannot apply it.
static bool isReset(const ParsedHACommandPayload& p) {
    ParsedHACommandPayload reset;
    memset(&reset, 0, sizeof(reset));
    reset.spoolman_id = -1;
    return memcmp(&p, &reset, sizeof(p)) == 0;
}

// Fills p as an earlier, accepted command would have.
static void fillFromEarlierCommand(ParsedHACommandPayload& p) {
    parseHACommandPayload("{\"uid\":\"OLD\",\"remaining_g\":5,\"spoolman_id\":3}", p);
}

// Counts the bytes held at once, to bound the parser's heap use, and can fail
// requests for more memory, numbered from 0: only request `failOnly` (one block
// that does not fit a fragmented heap), or every one from `failFrom` on (heap
// exhausted). Shrinking never fails, as with a real heap; ArduinoJson relies
// on it.
struct TestAllocator : ArduinoJson::Allocator {
    int failOnly = -1;
    int failFrom = -1;
    int requests = 0;
    size_t live = 0;
    size_t peak = 0;

    void* allocate(size_t n) override {
        if (outOfMemory()) return nullptr;
        size_t* h = static_cast<size_t*>(malloc(sizeof(size_t) + n));
        if (!h) return nullptr;
        *h = n;
        add(n);
        return h + 1;
    }
    void deallocate(void* p) override {
        if (!p) return;
        size_t* h = static_cast<size_t*>(p) - 1;
        live -= *h;
        free(h);
    }
    void* reallocate(void* p, size_t n) override {
        if (!p) return allocate(n);
        size_t* h = static_cast<size_t*>(p) - 1;
        const size_t old = *h;
        if (n > old && outOfMemory()) return nullptr;
        size_t* moved = static_cast<size_t*>(realloc(h, sizeof(size_t) + n));
        if (!moved) return nullptr;
        live -= old;
        *moved = n;
        add(n);
        return moved + 1;
    }

private:
    bool outOfMemory() {
        const int n = requests++;
        return n == failOnly || (failFrom >= 0 && n >= failFrom);
    }
    void add(size_t n) {
        live += n;
        if (live > peak) peak = live;
    }
};

// The MQTT callback copies a command into a 1536-byte buffer, so the parser
// never sees more than 1535 characters.
static constexpr size_t kMaxPayloadChars = 1535;

// {"manufacturer":"xxx…"} filling the whole buffer: every byte is kept.
static std::string longestKeptString() {
    const std::string head = "{\"manufacturer\":\"", tail = "\"}";
    return head + std::string(kMaxPayloadChars - head.size() - tail.size(), 'x') + tail;
}

// {"note":"xxx…","remaining_g":5} filling the whole buffer: the filter drops it.
static std::string longestDroppedString() {
    const std::string head = "{\"note\":\"", tail = "\",\"remaining_g\":5}";
    return head + std::string(kMaxPayloadChars - head.size() - tail.size(), 'x') + tail;
}

static bool test_full_payload() {
    ParsedHACommandPayload p;
    TEST_ASSERT(parseHACommandPayload(
        "{\"uid\":\"04A1B2C3\",\"filament_type\":\"PLA\",\"color\":\"#FF0000\","
        "\"manufacturer\":\"Prusament\",\"initial_weight_g\":1000,\"remaining_g\":512.5,"
        "\"spoolman_id\":17}", p));
    TEST_ASSERT(p.has_uid);
    TEST_ASSERT_STR_EQ(p.uid, "04A1B2C3");
    TEST_ASSERT_STR_EQ(p.filament_type, "PLA");
    TEST_ASSERT_STR_EQ(p.color, "#FF0000");
    TEST_ASSERT_STR_EQ(p.manufacturer, "Prusament");
    TEST_ASSERT(p.has_initial_weight_g);
    TEST_ASSERT_FLOAT_NEAR(p.initial_weight_g, 1000.0f, 0.01f);
    TEST_ASSERT(p.has_remaining_g);
    TEST_ASSERT_FLOAT_NEAR(p.remaining_g, 512.5f, 0.01f);
    TEST_ASSERT(p.has_spoolman_id);
    TEST_ASSERT_EQ(p.spoolman_id, 17);
    return true;
}

static bool test_absent_fields_keep_defaults() {
    ParsedHACommandPayload p;
    TEST_ASSERT(parseHACommandPayload("{\"remaining_g\":10}", p));
    TEST_ASSERT(!p.has_uid);
    TEST_ASSERT(!p.has_spoolman_id);
    TEST_ASSERT_EQ(p.spoolman_id, -1);
    TEST_ASSERT(p.has_remaining_g);
    return true;
}

static bool test_nested_fields_are_ignored() {
    ParsedHACommandPayload p;
    TEST_ASSERT(parseHACommandPayload("{\"meta\":{\"uid\":\"NESTED\",\"remaining_g\":1},\"uid\":\"TOP\"}", p));
    TEST_ASSERT_STR_EQ(p.uid, "TOP");
    TEST_ASSERT(!p.has_remaining_g);
    return true;
}

static bool test_empty_string_counts_as_absent() {
    ParsedHACommandPayload p;
    TEST_ASSERT(parseHACommandPayload("{\"uid\":\"\",\"color\":\"\"}", p));
    TEST_ASSERT(!p.has_uid);
    TEST_ASSERT(!p.has_color);
    return true;
}

static bool test_wrong_types_are_ignored() {
    ParsedHACommandPayload p;
    TEST_ASSERT(parseHACommandPayload(
        "{\"spoolman_id\":17.0,\"remaining_g\":\"12\",\"initial_weight_g\":true}", p));
    TEST_ASSERT(!p.has_spoolman_id);
    TEST_ASSERT_EQ(p.spoolman_id, -1);
    TEST_ASSERT(!p.has_remaining_g);
    TEST_ASSERT(!p.has_initial_weight_g);
    return true;
}

static bool test_long_strings_are_truncated() {
    ParsedHACommandPayload p;
    TEST_ASSERT(parseHACommandPayload("{\"filament_type\":\"PLA-CF-SUPER-LONG-NAME\"}", p));
    TEST_ASSERT_STR_EQ(p.filament_type, "PLA-CF-SUPER-LO");
    return true;
}

static bool test_non_object_is_rejected() {
    ParsedHACommandPayload p;
    TEST_ASSERT(!parseHACommandPayload("[1,2]", p));
    TEST_ASSERT(!parseHACommandPayload("", p));
    return true;
}

static bool test_data_after_the_object_is_rejected() {
    ParsedHACommandPayload p;
    fillFromEarlierCommand(p);
    TEST_ASSERT(!parseHACommandPayload("{\"remaining_g\":10}garbage", p));
    TEST_ASSERT(isReset(p));
    TEST_ASSERT(!parseHACommandPayload("{\"remaining_g\":10}{\"remaining_g\":20}", p));
    TEST_ASSERT(!parseHACommandPayload("{\"remaining_g\":10},", p));
    return true;
}

static bool test_whitespace_around_the_object_is_accepted() {
    ParsedHACommandPayload p;
    TEST_ASSERT(parseHACommandPayload("  {\"remaining_g\":10} \r\n\t", p));
    TEST_ASSERT(p.has_remaining_g);
    TEST_ASSERT_FLOAT_NEAR(p.remaining_g, 10.0f, 0.01f);
    return true;
}

static bool test_truncated_object_is_rejected() {
    ParsedHACommandPayload p;
    TEST_ASSERT(!parseHACommandPayload("{\"remaining_g\":10", p));
    TEST_ASSERT(!parseHACommandPayload("{\"uid\":\"04A1", p));
    return true;
}

static bool test_weights_from_0_to_100kg_are_accepted() {
    ParsedHACommandPayload p;
    TEST_ASSERT(parseHACommandPayload("{\"initial_weight_g\":100000,\"remaining_g\":0}", p));
    TEST_ASSERT(p.has_initial_weight_g);
    TEST_ASSERT_FLOAT_NEAR(p.initial_weight_g, 100000.0f, 0.01f);
    TEST_ASSERT(p.has_remaining_g);
    TEST_ASSERT_FLOAT_NEAR(p.remaining_g, 0.0f, 0.01f);
    return true;
}

static bool test_weights_out_of_range_are_rejected() {
    ParsedHACommandPayload p;
    TEST_ASSERT(!parseHACommandPayload("{\"initial_weight_g\":100000.5}", p));
    TEST_ASSERT(!parseHACommandPayload("{\"remaining_g\":-1}", p));
    // Finite, but no spool weighs that
    TEST_ASSERT(!parseHACommandPayload("{\"initial_weight_g\":1e10}", p));
    // Beyond float range: would arrive as infinity
    TEST_ASSERT(!parseHACommandPayload("{\"initial_weight_g\":1e1000}", p));
    TEST_ASSERT(!parseHACommandPayload("{\"initial_weight_g\":-1e1000}", p));
    TEST_ASSERT(!parseHACommandPayload("{\"remaining_g\":1e39}", p));
    // initial_weight_g is read before remaining_g fails: nothing may be left
    fillFromEarlierCommand(p);
    TEST_ASSERT(!parseHACommandPayload("{\"uid\":\"04A1\",\"initial_weight_g\":1000,\"remaining_g\":1e39}", p));
    TEST_ASSERT(isReset(p));
    return true;
}

static bool test_unknown_fields_are_skipped() {
    ParsedHACommandPayload p;
    TEST_ASSERT(parseHACommandPayload(
        "{\"note\":\"anything\",\"list\":[1,{\"a\":[2,3]}],\"remaining_g\":42,\"extra\":null}", p));
    TEST_ASSERT(p.has_remaining_g);
    TEST_ASSERT_FLOAT_NEAR(p.remaining_g, 42.0f, 0.01f);
    // A broken string inside a skipped field still rejects the payload
    TEST_ASSERT(!parseHACommandPayload("{\"note\":\"x,\"remaining_g\":42}", p));
    return true;
}

// Whichever allocation fails, the result is the whole payload or nothing: a
// field lost to a full filter would otherwise parse as absent.
static bool test_running_out_of_memory_never_gives_a_partial_result() {
    const char* payload = "{\"uid\":\"OTHER\",\"initial_weight_g\":500,\"remaining_g\":100}";
    TestAllocator counter;
    ParsedHACommandPayload whole;
    TEST_ASSERT(parseHACommandPayload(payload, whole, &counter));
    TEST_ASSERT(counter.requests > 0);

    int rejected = 0;
    for (int k = 0; k < counter.requests; k++) {
        for (const bool onlyThisOne : {true, false}) {
            TestAllocator allocator;
            (onlyThisOne ? allocator.failOnly : allocator.failFrom) = k;
            ParsedHACommandPayload p;
            if (parseHACommandPayload(payload, p, &allocator)) {
                TEST_ASSERT(memcmp(&p, &whole, sizeof(p)) == 0);
            } else {
                TEST_ASSERT(isReset(p));
                rejected++;
            }
        }
    }
    TEST_ASSERT(rejected > 0);
    return true;
}

// Peak heap per command. ArduinoJson sizes its pools by pointer size: a 32-bit
// build (-m32) matches the ESP32, a 64-bit one takes about three times as much.
static bool test_heap_use_is_bounded() {
    struct Case { const char* name; std::string payload; size_t max32, max64; };
    const Case cases[] = {
        {"typical write_tag",
         "{\"uid\":\"04A1B2C3D4E5F6\",\"filament_type\":\"PETG\",\"color\":\"#1A2B3C\","
         "\"manufacturer\":\"Prusament\",\"initial_weight_g\":1000,\"remaining_g\":750,"
         "\"spoolman_id\":42}", 2048, 6144},
        {"1535 B kept string", longestKeptString(), 4096, 8192},
        {"1535 B dropped string", longestDroppedString(), 2048, 6144},
    };
    for (const Case& c : cases) {
        TEST_ASSERT(c.payload.size() <= kMaxPayloadChars);
        TestAllocator allocator;
        ParsedHACommandPayload p;
        TEST_ASSERT(parseHACommandPayload(c.payload.c_str(), p, &allocator));
        printf("    %-22s %4zu B payload, peak heap %5zu B\n", c.name, c.payload.size(), allocator.peak);
        TEST_ASSERT(allocator.peak <= (sizeof(void*) == 4 ? c.max32 : c.max64));
        TEST_ASSERT_EQ(allocator.live, (size_t)0);  // all returned
    }
    return true;
}

int main() {
    printf("=== HA command payload tests ===\n");
    RUN_TEST(test_full_payload);
    RUN_TEST(test_absent_fields_keep_defaults);
    RUN_TEST(test_nested_fields_are_ignored);
    RUN_TEST(test_empty_string_counts_as_absent);
    RUN_TEST(test_wrong_types_are_ignored);
    RUN_TEST(test_long_strings_are_truncated);
    RUN_TEST(test_non_object_is_rejected);
    RUN_TEST(test_data_after_the_object_is_rejected);
    RUN_TEST(test_whitespace_around_the_object_is_accepted);
    RUN_TEST(test_truncated_object_is_rejected);
    RUN_TEST(test_weights_from_0_to_100kg_are_accepted);
    RUN_TEST(test_weights_out_of_range_are_rejected);
    RUN_TEST(test_unknown_fields_are_skipped);
    RUN_TEST(test_running_out_of_memory_never_gives_a_partial_result);
    RUN_TEST(test_heap_use_is_bounded);
    print_test_summary();
    return _tests_failed == 0 ? 0 : 1;
}
