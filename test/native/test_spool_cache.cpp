// Spool cache record/emitter tests: CachedSpool -> Spoolman-shaped JSON with
// the exact field list fillFromSpoolman (SharedJS.h) and renderSpoolRow
// (ReaderHTML.h) read. Escaping, zero-value, truncation, and batched output.
#include "../../src/SpoolCacheJson.h"
#include <cfloat>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

static CachedSpool makeFull() {
    CachedSpool s;
    memset(&s, 0, sizeof(s));
    s.id = 7;
    s.remaining_g = 812.5f;
    s.initial_g = 1000.0f;
    s.density = 1.24f;
    s.diameter = 1.75f;
    s.extruder_temp = 215;
    s.bed_temp = 60;
    strcpy(s.vendor, "Prusament");
    strcpy(s.material, "PLA");
    strcpy(s.name, "Galaxy Black");
    strcpy(s.color_hex, "1A2B3C");
    return s;
}

static CachedSpool makeOversize() {
    CachedSpool s = makeFull();
    memset(s.name, '\n', sizeof(s.name) - 1);
    s.name[sizeof(s.name) - 1] = '\0';
    return s;
}

static CachedSpool makeWorstCase() {
    CachedSpool s;
    memset(&s, 0, sizeof(s));
    s.id = INT32_MIN;
    s.remaining_g = -FLT_MAX;
    s.initial_g = -FLT_MAX;
    s.density = -FLT_MAX;
    s.diameter = -FLT_MAX;
    s.extruder_temp = 65535;
    s.bed_temp = 65535;
    memset(s.vendor, 0x01, sizeof(s.vendor) - 1);
    memset(s.material, 0x01, sizeof(s.material) - 1);
    memset(s.name, 0x01, sizeof(s.name) - 1);
    memset(s.color_hex, 0x01, sizeof(s.color_hex) - 1);
    return s;
}

static std::string emitOne(const CachedSpool& s) {
    char tmp[1024];
    size_t n = spoolCacheEmitJson(s, tmp, sizeof(tmp));
    return std::string(tmp, n);
}

struct BatchRun {
    std::vector<std::string> chunks;
    std::string payload;
    bool canaryIntact = true;
    bool chunksInBounds = true;
};

static BatchRun runBatch(const CachedSpool* recs, size_t count, size_t bufSize) {
    BatchRun r;
    std::vector<char> buf(bufSize + 16, 'Z');
    spoolCacheEmitArray(recs, count, buf.data(), bufSize,
                        [&r, bufSize](const char* p, size_t n) {
                            if (n == 0 || n > bufSize) r.chunksInBounds = false;
                            r.chunks.emplace_back(p, n);
                            r.payload.append(p, n);
                        });
    for (size_t i = bufSize; i < buf.size(); i++) {
        if (buf[i] != 'Z') r.canaryIntact = false;
    }
    return r;
}

int main() {
    printf("=== Spool cache JSON tests ===\n");

    // 1. Full record emits every field, Spoolman-shaped.
    CachedSpool full = makeFull();
    char out[512];
    size_t n = spoolCacheEmitJson(full, out, sizeof(out));
    const char* golden =
        "{\"id\":7,\"remaining_weight\":812.5,\"filament\":{\"name\":\"Galaxy Black\","
        "\"material\":\"PLA\",\"color_hex\":\"1A2B3C\",\"weight\":1000,\"density\":1.24,"
        "\"diameter\":1.75,\"settings_extruder_temp\":215,\"settings_bed_temp\":60,"
        "\"vendor\":{\"name\":\"Prusament\"}}}";
    CHECK(n == strlen(golden) && memcmp(out, golden, n + 1) == 0,
          "full record matches the golden Spoolman-shaped JSON");

    // 2. Vendor/name containing " and \ emit escaped; control char (\n) escapes.
    CachedSpool esc = makeFull();
    strcpy(esc.name, "A\"B\\C\nD");
    n = spoolCacheEmitJson(esc, out, sizeof(out));
    CHECK(n > 0 && strstr(out, "\"name\":\"A\\\"B\\\\C\\u000aD\"") != nullptr,
          "quote, backslash and newline escapes in name");

    // 2b. Worst-case expansion: every name byte a control char (6x growth)
    // must escape completely, not fall back to an empty field.
    CachedSpool ctl = makeFull();
    memset(ctl.name, '\n', sizeof(ctl.name) - 1);
    ctl.name[sizeof(ctl.name) - 1] = '\0';
    n = spoolCacheEmitJson(ctl, out, sizeof(out));
    {
        int reps = 0;
        for (const char* p = out; (p = strstr(p, "\\u000a")) != nullptr; p += 6) reps++;
        CHECK(n > 0 && reps == (int)(sizeof(ctl.name) - 1),
              "all-control-char name escapes fully (6x expansion)");
    }

    // 3. Zero/empty numeric fields emit 0 values.
    CachedSpool zero;
    memset(&zero, 0, sizeof(zero));
    zero.id = 1;
    n = spoolCacheEmitJson(zero, out, sizeof(out));
    const char* zeroGolden =
        "{\"id\":1,\"remaining_weight\":0,\"filament\":{\"name\":\"\",\"material\":\"\","
        "\"color_hex\":\"\",\"weight\":0,\"density\":0,\"diameter\":0,"
        "\"settings_extruder_temp\":0,\"settings_bed_temp\":0,\"vendor\":{\"name\":\"\"}}}";
    CHECK(n == strlen(zeroGolden) && memcmp(out, zeroGolden, n + 1) == 0,
          "zero record emits 0 values and empty strings");

    // 4. Truncation: outSize smaller than needed returns 0, NUL at out[0].
    char small[16];
    memset(small, 'X', sizeof(small));
    n = spoolCacheEmitJson(full, small, sizeof(small));
    CHECK(n == 0 && small[0] == '\0', "overflow returns 0 with NUL at out[0]");

    // 5-14. Batched array output: same bytes as per-record output, packed into
    // chunks of at most bufSize, never a zero-length chunk, never past bufSize.
    {
        BatchRun r = runBatch(nullptr, 0, kSpoolCacheBatchBytes);
        CHECK(r.payload == "[]" && r.chunks.size() == 1 && r.chunksInBounds,
              "empty cache emits [] in one chunk");
    }

    CachedSpool five[5];
    std::string fiveRec[5];
    for (int i = 0; i < 5; i++) {
        five[i] = makeFull();
        five[i].id = i + 1;
        fiveRec[i] = emitOne(five[i]);
    }
    const size_t L = fiveRec[0].size();

    {
        BatchRun r = runBatch(five, 1, kSpoolCacheBatchBytes);
        CHECK(r.payload == "[" + fiveRec[0] + "]" && r.chunks.size() == 1,
              "one record emits [rec] in one chunk");
    }
    {
        BatchRun r = runBatch(five, 5, 2 * L + 3);
        bool shape = r.chunks.size() == 3 &&
                     r.chunks[0] == "[" + fiveRec[0] + "," + fiveRec[1] &&
                     r.chunks[1] == "," + fiveRec[2] + "," + fiveRec[3] &&
                     r.chunks[2] == "," + fiveRec[4] + "]";
        CHECK(shape && r.canaryIntact && r.chunksInBounds,
              "records that exactly fill the buffer share a chunk, no overrun");
    }
    {
        BatchRun r = runBatch(five, 5, 2 * L + 2);
        bool shape = r.chunks.size() == 5 &&
                     r.chunks[0] == "[" + fiveRec[0] &&
                     r.chunks[1] == "," + fiveRec[1] &&
                     r.chunks[4] == "," + fiveRec[4] + "]";
        CHECK(shape && r.canaryIntact && r.chunksInBounds,
              "one byte short moves the next record to a new chunk");
    }
    {
        BatchRun r = runBatch(five, 1, L + 2);
        CHECK(r.chunks.size() == 1 && r.chunks[0].size() == L + 2 &&
              r.payload == "[" + fiveRec[0] + "]" && r.canaryIntact,
              "closing bracket may fill the last byte without an extra chunk");
    }

    CachedSpool big = makeOversize();
    CHECK(emitOne(big).size() > L + 50, "oversize fixture is larger than the small buffer");
    {
        CachedSpool recs[4] = {five[0], big, big, five[2]};
        BatchRun r = runBatch(recs, 4, L + 50);
        CHECK(r.payload == "[" + fiveRec[0] + "," + fiveRec[2] + "]" &&
              r.chunksInBounds && r.canaryIntact,
              "records too big for an empty buffer are skipped, no empty chunk");
    }
    {
        CachedSpool recs[2] = {big, five[1]};
        BatchRun r = runBatch(recs, 2, L + 50);
        CHECK(r.payload == "[" + fiveRec[1] + "]" && r.chunksInBounds,
              "skipped first record leaves no leading comma");
    }
    {
        BatchRun r = runBatch(&big, 1, L + 50);
        CHECK(r.payload == "[]" && r.chunksInBounds, "all records skipped still emits []");
    }
    {
        CachedSpool recs[41];
        std::string expected = "[";
        for (int i = 0; i < 41; i++) {
            recs[i] = makeFull();
            recs[i].id = i + 1;
            if (i > 0) expected += ",";
            expected += emitOne(recs[i]);
        }
        expected += "]";
        BatchRun r = runBatch(recs, 41, kSpoolCacheBatchBytes);
        CHECK(r.payload == expected, "41 records: payload identical to per-record output");
        CHECK(r.chunks.size() == 7 && r.chunksInBounds && r.canaryIntact,
              "41 records pack into 7 chunks of at most 1460 bytes");
    }
    {
        CachedSpool worst = makeWorstCase();
        char wbuf[kSpoolCacheBatchBytes];
        size_t wn = spoolCacheEmitJson(worst, wbuf + 1, sizeof(wbuf) - 1);
        printf("  worst-case record: %zu bytes\n", wn);
        CHECK(wn > 0 && wn + 2 <= kSpoolCacheBatchBytes,
              "worst-case record plus comma fits an empty batch buffer");
        CachedSpool recs[3] = {worst, worst, worst};
        std::string w = emitOne(worst);
        BatchRun r = runBatch(recs, 3, kSpoolCacheBatchBytes);
        CHECK(r.payload == "[" + w + "," + w + "," + w + "]" && r.chunksInBounds,
              "worst-case records are never skipped at production size");
    }

    // 15. The batch size is the pinned TCP MSS, not an incidental number.
    CHECK(kSpoolCacheBatchBytes == 1460, "batch buffer is exactly 1460 bytes");

    // 16-17. Minimum legal buffer (bufSize == 2): no record can fit an empty
    // buffer, so every record is skipped and only the brackets are emitted.
    {
        BatchRun r = runBatch(nullptr, 0, 2);
        CHECK(r.payload == "[]" && r.chunks.size() == 1 && r.chunks[0] == "[]" &&
              r.chunksInBounds && r.canaryIntact,
              "empty cache at minimum buffer size emits [] in one chunk");
    }
    {
        BatchRun r = runBatch(five, 1, 2);
        bool shape = r.chunks.size() == 2 && r.chunks[0] == "[" && r.chunks[1] == "]";
        CHECK(shape && r.payload == "[]" && r.chunksInBounds && r.canaryIntact,
              "minimum buffer flushes brackets separately and skips the record");
    }

    if (failures == 0) printf("All spool cache tests passed\n");
    else printf("%d test(s) FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
