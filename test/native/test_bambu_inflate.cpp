// Raw DEFLATE decoder and CRC-32 tests — #388. The packed streams come from
// gen_bambu_zip_vectors.py, which checked each one against zlib: the good ones
// unpack to the bytes expected here, the bad ones zlib refuses too.
#include "BambuCrc32.h"
#include "BambuInflate.h"
#include "bambu_inflate_vectors.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

using Result = BambuInflate::Result;

static const size_t GOOD_COUNT = sizeof(BAMBU_INFLATE_GOOD) / sizeof(BAMBU_INFLATE_GOOD[0]);
static const size_t BAD_COUNT = sizeof(BAMBU_INFLATE_BAD) / sizeof(BAMBU_INFLATE_BAD[0]);

// The window sits between two guard areas so a write outside it shows up even
// without a sanitizer.
static const size_t GUARD = 256;
static const uint8_t GUARD_BYTE = 0xA5;
static uint8_t arena[GUARD + BambuInflate::WINDOW_SIZE + GUARD];
static uint8_t* const window = arena + GUARD;
static BambuInflate inflater;

struct Source {
    std::vector<uint8_t> data;
    size_t at = 0;
    int endAnswer = -1;
    bool ended = false;
    bool askedAfterEnd = false;
};

static int readSource(void* ctx) {
    Source* s = static_cast<Source*>(ctx);
    if (s->ended) s->askedAfterEnd = true;
    if (s->at >= s->data.size()) {
        s->ended = true;
        return s->endAnswer;
    }
    return s->data[s->at++];
}

struct Sink {
    std::vector<uint8_t> bytes;
    size_t calls = 0;
    size_t failAtCall = 0;  // 1-based; 0 never fails
    bool shapeOk = true;    // full windows, then at most one shorter piece
    bool sawShort = false;
};

// No test stream unpacks to this much, so a decoder that runs away is stopped
// by a refused write instead of filling the machine's memory.
static const size_t SINK_LIMIT = 64u * 1024 * 1024;

static bool writeSink(void* ctx, const uint8_t* data, size_t len) {
    Sink* s = static_cast<Sink*>(ctx);
    s->calls++;
    if (data != window || len == 0 || len > BambuInflate::WINDOW_SIZE || s->sawShort) s->shapeOk = false;
    if (len < BambuInflate::WINDOW_SIZE) s->sawShort = true;
    if (s->calls == s->failAtCall || s->bytes.size() + len > SINK_LIMIT) return false;
    s->bytes.insert(s->bytes.end(), data, data + len);
    return true;
}

struct Run {
    Result result = Result::BadData;
    std::vector<uint8_t> bytes;
    size_t consumed = 0;
    size_t writeCalls = 0;
    bool sound = false;  // guards intact, counters agree with the callbacks, call rules kept
};

static uint32_t crcOf(const std::vector<uint8_t>& bytes) {
    BambuCrc32 crc;
    crc.update(bytes.data(), bytes.size());
    return crc.value();
}

static Run inflateBytes(const uint8_t* data, size_t len, size_t failAtCall = 0, size_t garbageAfter = 0,
                        int endAnswer = -1) {
    memset(arena, GUARD_BYTE, GUARD);
    memset(arena + GUARD + BambuInflate::WINDOW_SIZE, GUARD_BYTE, GUARD);
    Source source;
    source.data.assign(data, data + len);
    source.data.insert(source.data.end(), garbageAfter, 0xFF);
    source.endAnswer = endAnswer;
    Sink sink;
    sink.failAtCall = failAtCall;

    Run run;
    run.result = inflater.run(window, readSource, &source, writeSink, &sink);
    run.consumed = source.at;
    run.writeCalls = sink.calls;
    run.sound = sink.shapeOk && !source.askedAfterEnd &&
                inflater.bytesIn() == source.at && inflater.bytesOut() == sink.bytes.size();
    for (size_t i = 0; i < GUARD; i++) {
        if (arena[i] != GUARD_BYTE || arena[GUARD + BambuInflate::WINDOW_SIZE + i] != GUARD_BYTE) run.sound = false;
    }
    run.bytes.swap(sink.bytes);
    return run;
}

static Run inflateBytes(const std::vector<uint8_t>& packed, size_t failAtCall = 0) {
    return inflateBytes(packed.data(), packed.size(), failAtCall);
}

static uint32_t lcgState = 0;
static uint8_t lcgNext() {
    lcgState = lcgState * 1103515245u + 12345u;
    return static_cast<uint8_t>(lcgState >> 16);
}

// Twins of the pattern functions in gen_bambu_zip_vectors.py.
static std::vector<uint8_t> patternBytes(int pattern, size_t n, uint32_t seed) {
    std::vector<uint8_t> out;
    lcgState = seed;
    if (pattern == BAMBU_PATTERN_TEXT) {
        while (out.size() < n) {
            const int x = lcgNext() % 200;
            const int y = lcgNext() % 200;
            const int high = lcgNext();
            const int e = (high * 256 + lcgNext()) % 10000;
            char line[48];
            const int len = snprintf(line, sizeof(line), "G1 X%d Y%d E.%04d\n", x, y, e);
            out.insert(out.end(), line, line + len);
        }
        out.resize(n);
    } else if (pattern == BAMBU_PATTERN_RUNS) {
        const size_t third = n / 3;
        for (size_t i = 0; i < n; i++) {
            out.push_back(i < third ? 'a' : i < 2 * third ? static_cast<uint8_t>('a' + i % 3) : 0);
        }
    } else if (pattern == BAMBU_PATTERN_WINDOW) {
        for (size_t i = 0; i < n; i++) {
            if (i >= BAMBU_PATTERN_WINDOW_PERIOD) {
                out.push_back(out[i - BAMBU_PATTERN_WINDOW_PERIOD] ^ (i % 4099 == 0 ? 1 : 0));
            } else if (i < 400) {
                out.push_back(lcgNext());
            } else {
                out.push_back(static_cast<uint8_t>(i / 997));
            }
        }
    }
    return out;
}

static const BambuInflateVector& goodVector(const char* name) {
    for (size_t i = 0; i < GOOD_COUNT; i++) {
        if (strcmp(BAMBU_INFLATE_GOOD[i].name, name) == 0) return BAMBU_INFLATE_GOOD[i];
    }
    printf("  FAIL no vector named %s\n", name);
    failures++;
    return BAMBU_INFLATE_GOOD[0];
}

static const BambuInflateBadVector& badVector(const char* name) {
    for (size_t i = 0; i < BAD_COUNT; i++) {
        if (strcmp(BAMBU_INFLATE_BAD[i].name, name) == 0) return BAMBU_INFLATE_BAD[i];
    }
    printf("  FAIL no vector named %s\n", name);
    failures++;
    return BAMBU_INFLATE_BAD[0];
}

static std::vector<uint8_t> expectedPlain(const BambuInflateVector& v) {
    if (v.pattern != BAMBU_PATTERN_NONE) return patternBytes(v.pattern, v.plainLen, v.seed);
    if (v.plain) return std::vector<uint8_t>(v.plain, v.plain + v.plainLen);
    return std::vector<uint8_t>();
}

static void testCrc() {
    BambuCrc32 crc;
    CHECK(crc.value() == 0, "CRC of nothing is 0");

    const uint8_t digits[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    crc.update(digits, sizeof(digits));
    CHECK(crc.value() == 0xCBF43926u, "CRC of \"123456789\" is the standard check value");

    crc.reset();
    crc.update(digits, 4);
    const uint32_t part = crc.value();
    crc.update(digits + 4, 0);
    crc.update(digits + 4, 5);
    CHECK(part == 0x9BE3E0A3u && crc.value() == 0xCBF43926u,
          "pieces give the same CRC as the whole, and reading the value does not disturb it");

    uint8_t all[256];
    for (int i = 0; i < 256; i++) all[i] = static_cast<uint8_t>(i);
    crc.reset();
    crc.update(all, sizeof(all));
    CHECK(crc.value() == 0x29058C73u, "every byte value goes through its own table entry");
    CHECK(BAMBU_CRC32_TABLE.entry[1] == 0x77073096u && BAMBU_CRC32_TABLE.entry[255] == 0x2D02EF8Du,
          "table matches the published one at both ends");
}

static void testGoodVectors() {
    for (size_t i = 0; i < GOOD_COUNT; i++) {
        const BambuInflateVector& v = BAMBU_INFLATE_GOOD[i];
        const std::vector<uint8_t> expected = expectedPlain(v);
        const bool bytesKnown = v.plain || v.pattern != BAMBU_PATTERN_NONE || v.plainLen == 0;
        const Run run = inflateBytes(v.packed, v.packedLen, 0, 8);

        const size_t fullWindows = v.plainLen / BambuInflate::WINDOW_SIZE;
        const size_t calls = fullWindows + (v.plainLen % BambuInflate::WINDOW_SIZE ? 1 : 0);
        const bool ok = run.result == Result::Ok && run.sound && run.bytes.size() == v.plainLen &&
                        crcOf(run.bytes) == v.crc && (!bytesKnown || run.bytes == expected) &&
                        run.consumed == v.packedLen && run.writeCalls == calls;
        CHECK(ok, (std::string(v.name) + ": bytes, CRC, write calls, and no byte read past the stream").c_str());
    }
}

static void testBadVectors() {
    for (size_t i = 0; i < BAD_COUNT; i++) {
        const BambuInflateBadVector& v = BAMBU_INFLATE_BAD[i];
        const Run run = inflateBytes(v.packed, v.packedLen);
        CHECK(run.result == Result::BadData && run.sound, (std::string(v.name) + " is bad data").c_str());
    }
}

static void appendStored(std::vector<uint8_t>& out, const uint8_t* data, size_t len, bool last) {
    out.push_back(last ? 1 : 0);
    out.push_back(static_cast<uint8_t>(len));
    out.push_back(static_cast<uint8_t>(len >> 8));
    out.push_back(static_cast<uint8_t>(~len));
    out.push_back(static_cast<uint8_t>(~len >> 8));
    out.insert(out.end(), data, data + len);
}

static void testStoredBlocks() {
    const std::vector<uint8_t> plain = patternBytes(BAMBU_PATTERN_TEXT, 100000, 3);
    std::vector<uint8_t> packed;
    appendStored(packed, plain.data(), 65535, false);
    appendStored(packed, plain.data() + 65535, 1, false);
    appendStored(packed, plain.data(), 0, false);
    appendStored(packed, plain.data() + 65536, plain.size() - 65536, true);

    Run run = inflateBytes(packed);
    CHECK(run.result == Result::Ok && run.sound && run.bytes == plain && run.writeCalls == 4,
          "100 KB in stored blocks of 65535, 1, 0 and the rest");

    run = inflateBytes(packed.data(), packed.size() - 1);
    CHECK(run.result == Result::InputEnded && run.sound && run.bytes.size() == 3 * BambuInflate::WINDOW_SIZE,
          "a stored block cut short ends the input; only full windows were written");

    std::vector<uint8_t> wrong = packed;
    wrong[3] ^= 0x01;
    CHECK(inflateBytes(wrong).result == Result::BadData, "one wrong bit in a stored block's length check");
    wrong = packed;
    wrong[2] ^= 0x80;
    CHECK(inflateBytes(wrong).result == Result::BadData, "one wrong bit in a stored block's length");

    packed.clear();
    appendStored(packed, plain.data(), 0, true);
    run = inflateBytes(packed);
    CHECK(run.result == Result::Ok && run.bytes.empty() && run.writeCalls == 0,
          "an empty stored block gives no output and no write call");
}

static void testInputContract() {
    Run run = inflateBytes(nullptr, 0);
    CHECK(run.result == Result::InputEnded && run.sound && run.writeCalls == 0,
          "no input at all is a cut stream, not an empty file");

    const BambuInflateVector& v = goodVector("level 6, fixed Huffman block");
    run = inflateBytes(v.packed, v.packedLen - 1, 0, 0, -1000);
    CHECK(run.result == Result::InputEnded && run.sound, "any negative answer ends the input");
}

// A cut stream must never look complete, and the reader is not asked again
// once it has said it is empty.
static void testTruncation() {
    bool goodOk = true;
    for (size_t i = 0; i < GOOD_COUNT; i++) {
        const BambuInflateVector& v = BAMBU_INFLATE_GOOD[i];
        const std::vector<uint8_t> expected = expectedPlain(v);
        const bool bytesKnown = v.plain || v.pattern != BAMBU_PATTERN_NONE;
        for (size_t len = 0; len < v.packedLen; len++) {
            const Run run = inflateBytes(v.packed, len);
            bool ok = run.result == Result::InputEnded && run.sound && run.consumed == len;
            if (ok && bytesKnown) {
                ok = run.bytes.size() <= expected.size() &&
                     std::equal(run.bytes.begin(), run.bytes.end(), expected.begin());
            }
            if (!ok) {
                printf("  %s cut at %zu of %zu\n", v.name, len, v.packedLen);
                goodOk = false;
            }
        }
    }
    CHECK(goodOk, "every good stream cut at every length reports the input ended");

    bool badOk = true;
    for (size_t i = 0; i < BAD_COUNT; i++) {
        const BambuInflateBadVector& v = BAMBU_INFLATE_BAD[i];
        for (size_t len = 0; len < v.packedLen; len++) {
            const Run run = inflateBytes(v.packed, len);
            if ((run.result != Result::InputEnded && run.result != Result::BadData) || !run.sound) {
                printf("  %s cut at %zu\n", v.name, len);
                badOk = false;
            }
        }
    }
    CHECK(badOk, "every bad stream cut at every length is cut or bad, never complete");
}

static bool cleanRun(const Run& run, size_t packedLen) {
    const bool known = run.result == Result::Ok || run.result == Result::InputEnded ||
                       run.result == Result::BadData;
    // One symbol is at least one bit and gives at most 258 bytes.
    return known && run.sound && run.bytes.size() <= packedLen * 8 * 258;
}

static void testBitFlips() {
    bool ok = true;
    size_t flips = 0;
    std::vector<uint8_t> packed;
    for (size_t i = 0; i < GOOD_COUNT; i++) {
        const BambuInflateVector& v = BAMBU_INFLATE_GOOD[i];
        if (v.packedLen > 700) continue;
        packed.assign(v.packed, v.packed + v.packedLen);
        for (size_t bit = 0; bit < v.packedLen * 8; bit++, flips++) {
            packed[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
            if (!cleanRun(inflateBytes(packed), packed.size())) {
                printf("  %s with bit %zu flipped\n", v.name, bit);
                ok = false;
            }
            packed[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
        }
    }
    CHECK(ok && flips > 20000, "one flipped bit anywhere gives a clean result, in bounds");
}

static void testGarbage() {
    bool ok = true;
    uint32_t state = 20260388u;
    std::vector<uint8_t> packed;
    for (int round = 0; round < 60000; round++) {
        state = state * 1103515245u + 12345u;
        packed.resize(1 + (state >> 16) % 96);
        for (size_t i = 0; i < packed.size(); i++) {
            state = state * 1103515245u + 12345u;
            packed[i] = static_cast<uint8_t>(state >> 16);
        }
        // Two rounds in three are steered into a final dynamic or fixed
        // block, where the table checks are.
        if (round % 3 == 1) packed[0] = static_cast<uint8_t>((packed[0] & 0xF8) | 0x05);
        if (round % 3 == 2) packed[0] = static_cast<uint8_t>((packed[0] & 0xF8) | 0x03);
        if (!cleanRun(inflateBytes(packed), packed.size())) {
            printf("  garbage round %d\n", round);
            ok = false;
        }
    }
    CHECK(ok, "60000 random inputs give a clean result, in bounds");
}

static void testWriteFailure() {
    const BambuInflateVector& small = goodVector("level 6, fixed Huffman block");
    Run run = inflateBytes(small.packed, small.packedLen, 1);
    CHECK(run.result == Result::WriteFailed && run.sound && run.bytes.empty() && run.writeCalls == 1,
          "a refused final write fails the run");

    const BambuInflateVector& literal = goodVector("window filled exactly, then distance 32768");
    run = inflateBytes(literal.packed, literal.packedLen, 1);
    CHECK(run.result == Result::WriteFailed && run.sound && run.bytes.empty() && run.writeCalls == 1,
          "a refused write when a literal fills the window fails the run");

    const BambuInflateVector& runs = goodVector("level 9, long runs");
    run = inflateBytes(runs.packed, runs.packedLen, 1);
    CHECK(run.result == Result::WriteFailed && run.sound && run.bytes.empty() && run.writeCalls == 1,
          "a refused write when a copy fills the window fails the run");

    const BambuInflateVector& big = goodVector("level 6, 70 KB reaching back 32500 bytes");
    run = inflateBytes(big.packed, big.packedLen, 2);
    CHECK(run.result == Result::WriteFailed && run.sound && run.writeCalls == 2 &&
          run.bytes.size() == BambuInflate::WINDOW_SIZE,
          "a refused second write keeps the count of the first and stops there");

    const std::vector<uint8_t> plain = patternBytes(BAMBU_PATTERN_TEXT, 40000, 3);
    std::vector<uint8_t> packed;
    appendStored(packed, plain.data(), plain.size(), true);
    run = inflateBytes(packed, 1);
    CHECK(run.result == Result::WriteFailed && run.sound && run.bytes.empty() && run.writeCalls == 1,
          "a refused write inside a stored block fails the run");
}

// The object is reused for every file, so a run must not see what the one
// before it left behind.
static void testReuse() {
    const BambuInflateVector& big = goodVector("level 6, 70 KB reaching back 32500 bytes");
    const BambuInflateBadVector& early = badVector("distance before any output");
    const BambuInflateVector& small = goodVector("distance equal to the output so far");

    Run run = inflateBytes(big.packed, big.packedLen - 1);
    CHECK(run.result == Result::InputEnded && run.bytes.size() == 2 * BambuInflate::WINDOW_SIZE,
          "set-up: a cut run that has written two windows");
    run = inflateBytes(early.packed, early.packedLen);
    CHECK(run.result == Result::BadData && run.sound,
          "after a long run, a distance before the start is still refused");

    inflateBytes(big.packed, big.packedLen - 1);
    run = inflateBytes(small.packed, small.packedLen);
    CHECK(run.result == Result::Ok && run.sound && run.bytes == expectedPlain(small),
          "after a cut run, the next stream starts clean");

    run = inflateBytes(big.packed, big.packedLen);
    CHECK(run.result == Result::Ok && run.sound && run.bytes == expectedPlain(big),
          "after a short run, a long one is complete");
}

int main() {
    printf("=== Bambu inflate and CRC tests ===\n");
    testCrc();
    testGoodVectors();
    testBadVectors();
    testStoredBlocks();
    testInputContract();
    testTruncation();
    testBitFlips();
    testGarbage();
    testWriteFailure();
    testReuse();
    printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
