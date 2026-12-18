// Scan reports to Spoolman (#402): body builder, reader id, name, debounce,
// freshness and the mailbox ring.
#include "../../src/SpoolmanScanPing.h"
#include <cstdio>
#include <cstring>
#include <string>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

struct CountingLock {
    static int depth;
    static int maxDepth;
    static int locks;
    static bool unbalanced;
    void lock() {
        ++locks;
        if (++depth > maxDepth) maxDepth = depth;
    }
    void unlock() {
        if (--depth < 0) unbalanced = true;
    }
};
int CountingLock::depth = 0;
int CountingLock::maxDepth = 0;
int CountingLock::locks = 0;
bool CountingLock::unbalanced = false;

using Mailbox = ScanPingMailbox<CountingLock>;

static void testBody() {
    printf("-- body\n");
    char b[SCAN_PING_BODY_BUF];
    CHECK(scanPingBody(b, sizeof(b), "04A651AD8F6180", "spoolsense-4d9620", "SpoolSense 4d9620", "openprinttag") &&
              strcmp(b, "{\"uid\":\"04A651AD8F6180\",\"reader_id\":\"spoolsense-4d9620\","
                        "\"name\":\"SpoolSense 4d9620\",\"format\":\"openprinttag\"}") == 0,
          "issue example with format");
    CHECK(scanPingBody(b, sizeof(b), "04A651AD8F6180", "spoolsense-4d9620", "SpoolSense 4d9620", nullptr) &&
              strcmp(b, "{\"uid\":\"04A651AD8F6180\",\"reader_id\":\"spoolsense-4d9620\","
                        "\"name\":\"SpoolSense 4d9620\"}") == 0,
          "null format left out");
    CHECK(scanPingBody(b, sizeof(b), "04A6", "r", "n", "") && strstr(b, "format") == nullptr,
          "empty format left out");
    CHECK(scanPingBody(b, sizeof(b), "04A6", "r", nullptr, nullptr) &&
              strcmp(b, "{\"uid\":\"04A6\",\"reader_id\":\"r\"}") == 0,
          "null name left out");
    CHECK(scanPingBody(b, sizeof(b), "04A6", "r", "a\"b\\c\nd\x01\x1f", nullptr) &&
              strcmp(b, "{\"uid\":\"04A6\",\"reader_id\":\"r\",\"name\":\"a\\\"b\\\\c\\u000ad\\u0001\\u001f\"}") == 0,
          "name quote, backslash and control characters escaped");
    CHECK(!scanPingBody(b, sizeof(b), "", "r", "n", nullptr) && b[0] == '\0', "empty uid refused");
    CHECK(!scanPingBody(b, sizeof(b), nullptr, "r", "n", nullptr), "null uid refused");
    CHECK(!scanPingBody(b, sizeof(b), "04A6", "", "n", nullptr), "empty reader id refused");

    const char* full = "{\"uid\":\"04A6\",\"reader_id\":\"r\"}";
    const size_t need = strlen(full) + 1;
    CHECK(scanPingBody(b, need, "04A6", "r", nullptr, nullptr) && strcmp(b, full) == 0, "exact fit accepted");
    bool allRefused = true;
    for (size_t n = 1; n < need; ++n) {
        char small[64];
        memset(small, 'X', sizeof(small));
        if (scanPingBody(small, n, "04A6", "r", nullptr, nullptr) || small[0] != '\0') allRefused = false;
    }
    CHECK(allRefused, "every short buffer refused and left empty, never a cut body");
    CHECK(!scanPingBody(b, 0, "04A6", "r", nullptr, nullptr), "zero size refused");

    // Worst case: 16-char uid, 64-char reader id, 64 control bytes, 32-char format
    std::string uid(16, 'A'), rid(64, 'r'), name(64, '\x01'), fmt(32, 'f');
    CHECK(scanPingBody(b, sizeof(b), uid.c_str(), rid.c_str(), name.c_str(), fmt.c_str()),
          "worst-case valid input fits SCAN_PING_BODY_BUF");
    CHECK(strlen(b) + 1 == SCAN_PING_BODY_BUF, "SCAN_PING_BODY_BUF is exactly the worst case");
}

static void testReaderId() {
    printf("-- reader id\n");
    char r[SCAN_PING_READER_ID_MAX + 1];
    CHECK(scanPingReaderId("4d9620", r, sizeof(r)) && strcmp(r, "spoolsense-4d9620") == 0, "device id appended");
    CHECK(scanPingReaderId("4d 96/20\"", r, sizeof(r)) && strcmp(r, "spoolsense-4d9620") == 0,
          "characters outside the pattern dropped");
    CHECK(scanPingReaderId("a.b_c:d-e", r, sizeof(r)) && strcmp(r, "spoolsense-a.b_c:d-e") == 0,
          ". _ : - kept");
    CHECK(scanPingReaderId("", r, sizeof(r)) && strcmp(r, "spoolsense") == 0, "empty id falls back");
    CHECK(scanPingReaderId(nullptr, r, sizeof(r)) && strcmp(r, "spoolsense") == 0, "null id falls back");
    CHECK(scanPingReaderId(" /\"", r, sizeof(r)) && strcmp(r, "spoolsense") == 0, "all-invalid id falls back");
    std::string longId(100, 'x');
    CHECK(scanPingReaderId(longId.c_str(), r, sizeof(r)) && strlen(r) == SCAN_PING_READER_ID_MAX,
          "capped at 64");
    char big[200];
    CHECK(scanPingReaderId(longId.c_str(), big, sizeof(big)) && strlen(big) == SCAN_PING_READER_ID_MAX,
          "capped at 64 with a larger buffer");
    char small[12];
    CHECK(scanPingReaderId("4d9620", small, sizeof(small)) && strcmp(small, "spoolsense") == 0,
          "no room for the dash: no dangling dash");
    char tiny[5];
    CHECK(!scanPingReaderId("4d9620", tiny, sizeof(tiny)), "buffer smaller than the prefix refused");
    bool allMatch = true;
    for (const char* p = r; *p; ++p) allMatch = allMatch && scanPingReaderIdChar((unsigned char)*p);
    CHECK(allMatch, "result matches the pattern");
}

static void testName() {
    printf("-- name\n");
    char n[SCAN_PING_NAME_MAX + 1];
    CHECK(scanPingName("spoolsense", "spoolsense", "4d9620", n, sizeof(n)) && strcmp(n, "SpoolSense 4d9620") == 0,
          "default hostname -> SpoolSense <id>");
    CHECK(scanPingName("garage-scanner", "spoolsense", "4d9620", n, sizeof(n)) && strcmp(n, "garage-scanner") == 0,
          "user hostname preferred");
    CHECK(scanPingName("", "spoolsense", "4d9620", n, sizeof(n)) && strcmp(n, "SpoolSense 4d9620") == 0,
          "empty hostname -> SpoolSense <id>");
    CHECK(scanPingName(nullptr, "spoolsense", "", n, sizeof(n)) && strcmp(n, "SpoolSense") == 0,
          "no hostname, no id -> SpoolSense");
    std::string longName(80, 'h');
    CHECK(scanPingName(longName.c_str(), "spoolsense", "4d9620", n, sizeof(n)) && strlen(n) == SCAN_PING_NAME_MAX,
          "capped at 64 bytes");
    std::string utf = std::string(63, 'a') + "\xC3\xA9";  // 'e' acute straddles byte 64
    CHECK(scanPingName(utf.c_str(), "spoolsense", "", n, sizeof(n)) && strlen(n) == 63,
          "never cut inside a UTF-8 character");
    std::string longId(80, '9');
    CHECK(scanPingName("spoolsense", "spoolsense", longId.c_str(), n, sizeof(n)) && strlen(n) == SCAN_PING_NAME_MAX &&
              strncmp(n, "SpoolSense 999", 14) == 0,
          "long device id capped at 64");
    char small[8];
    CHECK(scanPingName("garage-scanner", "spoolsense", "", small, sizeof(small)) && strcmp(small, "garage-") == 0,
          "small buffer cuts, terminated");
}

static void testDebounce() {
    printf("-- debounce\n");
    CHECK(!scanPingDebounced(false, "04A6", 0, "04A6", 0, 2000), "nothing reported yet");
    CHECK(scanPingDebounced(true, "04A6", 1000, "04A6", 2999, 2000), "same uid 1999 ms later skipped");
    CHECK(!scanPingDebounced(true, "04A6", 1000, "04A6", 3000, 2000), "same uid 2000 ms later sent");
    CHECK(!scanPingDebounced(true, "04A6", 1000, "04A7", 1001, 2000), "other uid always sent");
    CHECK(scanPingDebounced(true, "04A6", 0xFFFFFC00u, "04A6", 975u, 2000),
          "across millis wrap: 1999 ms later skipped");
    CHECK(!scanPingDebounced(true, "04A6", 0xFFFFFC00u, "04A6", 976u, 2000),
          "across millis wrap: 2000 ms later sent");
    CHECK(!scanPingDebounced(true, "04A6", 5000, "04A6", 5000u + 0x80000000u, 2000),
          "very old report (25 days) never skips");
}

static void testFresh() {
    printf("-- fresh\n");
    CHECK(scanPingFresh(1000, 1000, 10000), "age 0 fresh");
    CHECK(scanPingFresh(11000, 1000, 10000), "age at the limit fresh");
    CHECK(!scanPingFresh(11001, 1000, 10000), "age past the limit stale");
    CHECK(scanPingFresh(0x00000100u, 0xFFFFFF00u, 10000), "fresh across millis wrap");
    CHECK(!scanPingFresh(0x00003000u, 0xFFFFF000u, 10000), "stale across millis wrap");
}

static void testStatus() {
    printf("-- status\n");
    CHECK(scanPingStatusOk(200), "200 ok");
    CHECK(!scanPingStatusOk(400) && !scanPingStatusOk(422) && !scanPingStatusOk(404) && !scanPingStatusOk(-1) &&
              !scanPingStatusOk(0) && !scanPingStatusOk(300),
          "400, 422, 404 (old Spoolman), transport errors fail");
}

static bool lockBalanced() { return CountingLock::depth == 0 && !CountingLock::unbalanced && CountingLock::maxDepth <= 1; }

static void testMailbox() {
    printf("-- mailbox\n");
    Mailbox m;
    ScanPingEntry e;
    CHECK(!m.pop(e) && m.size() == 0, "starts empty");

    CHECK(m.push("04:a6:51:ad", "OpenPrintTag", 100) == ScanPingPush::Queued, "first push queued");
    CHECK(m.pop(e) && strcmp(e.uid, "04A651AD") == 0 && e.format != nullptr &&
              strcmp(e.format, "openprinttag") == 0 && e.at == 100,
          "uid canonical, format mapped, time kept");
    CHECK(m.push("04A651AD", "OpenPrintTag", 1500) == ScanPingPush::Debounced && m.size() == 0,
          "same uid inside 2 s debounced, nothing queued");
    CHECK(m.push("04a651ad", nullptr, 2099) == ScanPingPush::Debounced, "debounce compares canonical uids");
    CHECK(m.push("04A651AD", "uid_only", 2100) == ScanPingPush::Queued, "same uid after 2 s queued");
    CHECK(m.pop(e) && e.format == nullptr, "unknown format stored as none");

    CHECK(m.push("not-hex", "OpenPrintTag", 3000) == ScanPingPush::BadUid && m.size() == 0, "non-hex uid dropped");
    CHECK(m.push("", nullptr, 3000) == ScanPingPush::BadUid, "empty uid dropped");
    CHECK(m.push(nullptr, nullptr, 3000) == ScanPingPush::BadUid, "null uid dropped");
    CHECK(m.push("0102030405060708090A", nullptr, 3000) == ScanPingPush::BadUid,
          "uid longer than 16 hex dropped, never cut");
    CHECK(m.push("0102030405060708A", nullptr, 3000) == ScanPingPush::BadUid, "17 hex dropped");
    CHECK(m.push("0102030405060708", nullptr, 3000) == ScanPingPush::Queued, "16 hex fits");
    m.clear();
    CHECK(m.push("0A0B0C0D", nullptr, 3500) == ScanPingPush::Queued, "valid uid reported");
    CHECK(m.push("not-hex", nullptr, 3600) == ScanPingPush::BadUid, "then a rejected uid");
    CHECK(m.push("0A0B0C0D", nullptr, 3700) == ScanPingPush::Debounced,
          "a rejected uid keeps the debounce history: same valid uid inside 2 s debounced");
    m.clear();

    // Fill past capacity: oldest dropped, order kept
    const char* uids[] = {"01", "02", "03", "04", "05", "06"};
    CHECK(m.push(uids[0], "TigerTag", 10000) == ScanPingPush::Queued, "1 queued");
    m.push(uids[1], nullptr, 10001);
    m.push(uids[2], nullptr, 10002);
    CHECK(m.push(uids[3], nullptr, 10003) == ScanPingPush::Queued && m.size() == SCAN_PING_SLOTS, "ring full");
    CHECK(m.push(uids[4], "bambu", 10004) == ScanPingPush::QueuedDroppedOldest && m.size() == SCAN_PING_SLOTS,
          "fifth drops the oldest");
    CHECK(m.push(uids[5], nullptr, 10005) == ScanPingPush::QueuedDroppedOldest, "sixth drops the next oldest");
    bool order = true;
    for (int i = 2; i < 6; ++i) order = order && m.pop(e) && strcmp(e.uid, uids[i]) == 0;
    CHECK(order, "remaining four come out oldest first");
    CHECK(!m.pop(e), "empty after draining");

    // Wrap the ring indices several times
    bool wrapOk = true;
    for (uint32_t i = 0; i < 25; ++i) {
        char u[8];
        snprintf(u, sizeof(u), "%04X", (unsigned)(0x100 + i));
        wrapOk = wrapOk && m.push(u, nullptr, 20000 + i) == ScanPingPush::Queued;
        wrapOk = wrapOk && m.pop(e) && strcmp(e.uid, u) == 0;
    }
    CHECK(wrapOk, "push/pop across many index wraps");

    // Re-report after a link change: bypasses the debounce, still bounded by the ring
    m.clear();
    CHECK(m.push("C0FFEE", "OpenTag3D", 40000) == ScanPingPush::Queued, "scan reported");
    CHECK(m.push("C0FFEE", "OpenTag3D", 40300) == ScanPingPush::Debounced, "plain repeat debounced");
    CHECK(m.push("C0FFEE", "OpenTag3D", 40500, true) == ScanPingPush::Queued && m.size() == 2,
          "re-report after a link change bypasses the debounce");
    CHECK(m.pop(e) && m.pop(e) && strcmp(e.uid, "C0FFEE") == 0 && e.format != nullptr &&
              strcmp(e.format, "opentag3d") == 0 && e.at == 40500,
          "re-report keeps the format and its own time");
    CHECK(m.push("C0FFEE", nullptr, 41000) == ScanPingPush::Debounced, "re-report restarts the debounce window");
    CHECK(m.push("nothex", nullptr, 41000, true) == ScanPingPush::BadUid, "bypass still drops a bad uid");
    for (int i = 0; i < 6; ++i) m.push("C0FFEE", nullptr, 42000 + i, true);
    CHECK(m.size() == SCAN_PING_SLOTS, "bypassed reports still bounded by the ring");
    m.clear();

    m.push("AA", nullptr, 30000);
    m.push("BB", nullptr, 30001);
    CHECK(m.clear() == 2 && m.size() == 0 && !m.pop(e), "clear empties the ring");
    CHECK(m.push("BB", nullptr, 30002) == ScanPingPush::Debounced, "clear keeps the debounce memory");

    CHECK(lockBalanced() && CountingLock::locks > 0, "every lock released, never nested");
}

static void testDrain() {
    printf("-- drain\n");
    auto yes = []() { return true; };
    {
        Mailbox m;
        size_t sent = 0;
        CHECK(scanPingDrain(m, 4, yes, [&](const ScanPingEntry&) { ++sent; return true; }) == 0 && sent == 0,
              "empty ring: nothing sent");
    }
    {
        // Each send lets a new scan in, as if one arrived during every POST
        Mailbox m;
        m.push("01", nullptr, 0);
        m.push("02", nullptr, 0);
        uint32_t t = 10000;
        unsigned next = 0x100;
        size_t sent = 0;
        const size_t present = m.size();
        size_t taken = scanPingDrain(m, present, yes, [&](const ScanPingEntry&) {
            char u[8];
            snprintf(u, sizeof(u), "%04X", next++);
            m.push(u, nullptr, t += 3000);
            ++sent;
            return true;
        });
        CHECK(taken == 2 && sent == 2 && m.size() == 2,
              "refilled while draining: stops after the reports present at the start");
    }
    {
        Mailbox m;
        for (int i = 0; i < 4; ++i) {
            char u[4];
            snprintf(u, sizeof(u), "%02X", i + 1);
            m.push(u, nullptr, 100 * i);
        }
        size_t sent = 0;
        size_t taken = scanPingDrain(m, 1000, yes, [&](const ScanPingEntry&) {
            m.push("FF", nullptr, 50000 + (uint32_t)sent * 3000);
            ++sent;
            return true;
        });
        CHECK(taken == SCAN_PING_SLOTS && sent == SCAN_PING_SLOTS, "limit capped at the ring size");
    }
    {
        Mailbox m;
        m.push("01", nullptr, 0);
        m.push("02", nullptr, 0);
        size_t sent = 0;
        size_t taken = scanPingDrain(m, 2, []() { return false; }, [&](const ScanPingEntry&) { ++sent; return true; });
        CHECK(taken == 0 && sent == 0 && m.size() == 2, "proceed() false: nothing taken, reports stay queued");
    }
    {
        Mailbox m;
        m.push("01", nullptr, 0);
        m.push("02", nullptr, 0);
        m.push("03", nullptr, 0);
        int calls = 0;
        size_t taken = scanPingDrain(m, 3, [&]() { return ++calls < 2; }, [](const ScanPingEntry&) { return true; });
        CHECK(taken == 1 && m.size() == 2, "proceed() checked before every report (OTA between reports)");
    }
    {
        Mailbox m;
        m.push("01", nullptr, 0);
        m.push("02", nullptr, 0);
        ScanPingEntry first{};
        size_t taken = scanPingDrain(m, 2, yes, [&](const ScanPingEntry& e) { first = e; return false; });
        CHECK(taken == 1 && strcmp(first.uid, "01") == 0 && m.size() == 1,
              "send() false stops after that report, oldest first");
    }
    {
        // OTA found after the pop: the report goes back to the front and is sent first later
        Mailbox m;
        m.push("01", "OpenSpool", 7);
        m.push("02", nullptr, 8);
        size_t taken = scanPingDrain(m, 2, yes, [&](const ScanPingEntry& e) { m.requeueFront(e); return false; });
        ScanPingEntry e{};
        CHECK(taken == 1 && m.size() == 2 && m.pop(e) && strcmp(e.uid, "01") == 0 && e.at == 7 &&
                  e.format != nullptr && strcmp(e.format, "openspool") == 0 && m.pop(e) && strcmp(e.uid, "02") == 0,
              "stop after pop keeps the report: requeued as the oldest, unchanged");
    }
    {
        Mailbox m;
        ScanPingEntry e{};
        m.push("01", nullptr, 0);
        CHECK(m.pop(e) && m.requeueFront(e) && m.size() == 1 && m.pop(e) && strcmp(e.uid, "01") == 0,
              "requeue into an empty ring");
        // Two more push/pop pairs leave head_ on the last slot; the next pop
        // wraps it to 0, so the requeue must wrap it back to the last slot.
        for (int i = 0; i < 2; ++i) {
            char u[4];
            snprintf(u, sizeof(u), "%02X", 0x20 + i);
            m.push(u, nullptr, 10000 + i * 5000);
            m.pop(e);
        }
        m.push("2F", nullptr, 30000);
        CHECK(m.pop(e) && m.requeueFront(e) && m.size() == 1 && m.pop(e) && strcmp(e.uid, "2F") == 0 &&
                  m.size() == 0,
              "requeue when the pop wrapped head to slot 0 (head wraps backwards)");
        m.push("0A", nullptr, 100);
        m.pop(e);
        for (int i = 0; i < 4; ++i) {
            char u[4];
            snprintf(u, sizeof(u), "%02X", 0x10 + i);
            m.push(u, nullptr, 200 + i);
        }
        CHECK(!m.requeueFront(e) && m.size() == SCAN_PING_SLOTS, "ring refilled meanwhile: requeue refused, ring intact");
        bool order = true;
        for (int i = 0; i < 4; ++i) {
            char u[4];
            snprintf(u, sizeof(u), "%02X", 0x10 + i);
            order = order && m.pop(e) && strcmp(e.uid, u) == 0;
        }
        CHECK(order, "refused requeue leaves the order alone");
    }
}

static void testBodyFromEntry() {
    printf("-- body from a mailbox entry\n");
    Mailbox m;
    m.push("04 A6 51 AD 8F 61 80", "OpenSpool", 1);
    ScanPingEntry e;
    char rid[SCAN_PING_READER_ID_MAX + 1], name[SCAN_PING_NAME_MAX + 1], body[SCAN_PING_BODY_BUF];
    CHECK(m.pop(e) && scanPingReaderId("4d9620", rid, sizeof(rid)) &&
              scanPingName("spoolsense", "spoolsense", "4d9620", name, sizeof(name)) &&
              scanPingBody(body, sizeof(body), e.uid, rid, name, e.format) &&
              strcmp(body, "{\"uid\":\"04A651AD8F6180\",\"reader_id\":\"spoolsense-4d9620\","
                           "\"name\":\"SpoolSense 4d9620\",\"format\":\"openspool\"}") == 0,
          "end to end");
}

int main() {
    testBody();
    testReaderId();
    testName();
    testDebounce();
    testFresh();
    testStatus();
    testMailbox();
    testDrain();
    testBodyFromEntry();
    printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "ALL PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
