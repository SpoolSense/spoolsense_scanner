#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>

#include "FirmwareBuildInfo.h"

#ifndef EXPECT_BOARD
#error "EXPECT_BOARD must be defined by the build (see test/native/Makefile)"
#endif

static int failures = 0;
#define CHECK(c, name) do { if (c) std::printf("  PASS  %s\n", name); else { std::printf("  FAIL  %s\n", name); failures++; } } while (0)

static bool commitIsUnknownOrHex(const char* s) {
    if (!s) return false;
    if (std::strcmp(s, "unknown") == 0) return true;
    size_t n = std::strlen(s);
    if (n < 4 || n > 40) return false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

int main() {
    char buf[64];

    int n = formatFirmwareLine(buf, sizeof(buf), "1.11.4", "6a4252f", "esp32c6");
    CHECK(n == 35, "case 1: returns 35");
    CHECK(std::strcmp(buf, "SpoolSense 1.11.4 (6a4252f) esp32c6") == 0,
          "case 1: full identity line");

    formatFirmwareLine(buf, sizeof(buf), "1.11.4", "", "esp32c6");
    CHECK(std::strcmp(buf, "SpoolSense 1.11.4 (unknown) esp32c6") == 0,
          "case 2: empty commit becomes unknown");

    formatFirmwareLine(buf, sizeof(buf), "1.11.4", nullptr, "esp32c6");
    CHECK(std::strcmp(buf, "SpoolSense 1.11.4 (unknown) esp32c6") == 0,
          "case 3: null commit becomes unknown");

    formatFirmwareLine(buf, sizeof(buf), nullptr, "6a4252f", nullptr);
    CHECK(std::strcmp(buf, "SpoolSense unknown (6a4252f) unknown") == 0,
          "case 4: null version and board become unknown");

    char small[12];
    std::memset(small, 'X', sizeof(small));
    n = formatFirmwareLine(small, sizeof(small), "1.11.4", "6a4252f", "esp32c6");
    CHECK(n == 35, "case 5: truncation still reports full length");
    CHECK(std::strcmp(small, "SpoolSense ") == 0,
          "case 5: truncated to 11 chars plus NUL");

    buf[0] = 'Z';
    CHECK(formatFirmwareLine(buf, 0, "1.11.4", "6a4252f", "esp32c6") == 0,
          "case 6: size 0 returns 0");
    CHECK(buf[0] == 'Z', "case 6: size 0 leaves the buffer untouched");

    CHECK(formatFirmwareLine(nullptr, 64, "1.11.4", "6a4252f", "esp32c6") == 0,
          "case 7: null out returns 0");

    formatFirmwareLine(buf, sizeof(buf), "", "6a4252f", "");
    CHECK(std::strcmp(buf, "SpoolSense unknown (6a4252f) unknown") == 0,
          "case 4b: empty version and board become unknown");

    char fit[36];
    std::memset(fit, 'Y', sizeof(fit));
    n = formatFirmwareLine(fit, sizeof(fit), "1.11.4", "6a4252f", "esp32c6");
    CHECK(n == 35 && std::strcmp(fit, "SpoolSense 1.11.4 (6a4252f) esp32c6") == 0,
          "boundary: exact-size buffer holds the whole line");
    CHECK(fit[35] == '\0', "boundary: exact-size buffer is NUL-terminated");

    char tight[35];
    std::memset(tight, 'Y', sizeof(tight));
    n = formatFirmwareLine(tight, sizeof(tight), "1.11.4", "6a4252f", "esp32c6");
    CHECK(n == 35, "boundary: one-short buffer still reports full length");
    CHECK(std::strlen(tight) == 34 &&
              std::memcmp(tight, "SpoolSense 1.11.4 (6a4252f) esp32c", 34) == 0,
          "boundary: one-short buffer truncates to 34 chars plus NUL");

    // The boot line buffer in main.cpp is char line[96]; the longest real case
    // (40-char commit, longest board name) must fit without truncation.
    char boot[96];
    n = formatFirmwareLine(boot, sizeof(boot), "1.11.4",
                           "0123456789abcdef0123456789abcdef01234567",
                           "esp32s3devkitc_bambu");
    CHECK(n == 81 && n < 96 && std::strlen(boot) == 81,
          "boundary: worst-case boot line fits in 96");

    // formatLogsWithIdentity: /logs must always start with the identity line.
    {
        char out[128];
        int n = formatLogsWithIdentity(out, sizeof(out), "1.11.4", "6a4252f",
                                       "esp32c6", "hello\nworld");
        CHECK(n == 47 &&
                  std::strcmp(out,
                              "SpoolSense 1.11.4 (6a4252f) esp32c6\n"
                              "hello\nworld") == 0,
              "prepend: identity line, newline, then log");

        n = formatLogsWithIdentity(out, sizeof(out), "1.11.4", "6a4252f",
                                   "esp32c6", "");
        CHECK(n == 36 &&
                  std::strcmp(out, "SpoolSense 1.11.4 (6a4252f) esp32c6\n") == 0,
              "prepend: empty log still yields identity line plus newline");

        n = formatLogsWithIdentity(out, sizeof(out), "1.11.4", "6a4252f",
                                   "esp32c6", nullptr);
        CHECK(n == 36 &&
                  std::strcmp(out, "SpoolSense 1.11.4 (6a4252f) esp32c6\n") == 0,
              "prepend: null log still yields identity line plus newline");

        char tight2[40];
        n = formatLogsWithIdentity(tight2, sizeof(tight2), "1.11.4", "6a4252f",
                                   "esp32c6", "hello");
        CHECK(n == 39 &&
                  std::strcmp(tight2,
                              "SpoolSense 1.11.4 (6a4252f) esp32c6\nhel") == 0,
              "prepend: log truncated to fit, NUL-terminated");

        char exact36[36];
        n = formatLogsWithIdentity(exact36, sizeof(exact36), "1.11.4",
                                   "6a4252f", "esp32c6", "hello");
        CHECK(n == 35 &&
                  std::strcmp(exact36, "SpoolSense 1.11.4 (6a4252f) esp32c6") == 0,
              "boundary: size 36 keeps identity only, no room for newline");

        char exact37[37];
        n = formatLogsWithIdentity(exact37, sizeof(exact37), "1.11.4",
                                   "6a4252f", "esp32c6", "hello");
        CHECK(n == 36 &&
                  std::strcmp(exact37,
                              "SpoolSense 1.11.4 (6a4252f) esp32c6\n") == 0,
              "boundary: size 37 fits identity plus newline, no log");

        // handleApiLogs passes log text living inside out at offset 97.
        char combined[4194];
        char* logs = combined + 97;
        std::strcpy(logs, "log text");
        n = formatLogsWithIdentity(combined, sizeof(combined), "1.11.4",
                                   "6a4252f", "esp32c6", logs);
        CHECK(n == 44 &&
                  std::strcmp(combined,
                              "SpoolSense 1.11.4 (6a4252f) esp32c6\n"
                              "log text") == 0,
              "prepend: overlapping in-buffer log is moved safely");

        char worst[4194];
        char biglog[4097];
        std::memset(biglog, 'x', sizeof(biglog) - 1);
        biglog[sizeof(biglog) - 1] = '\0';
        n = formatLogsWithIdentity(worst, sizeof(worst), "1.11.4",
                                   "0123456789abcdef0123456789abcdef01234567",
                                   "esp32s3devkitc_bambu", biglog);
        CHECK(n == 81 + 1 + 4096 && std::strlen(worst) == 81 + 1 + 4096,
              "boundary: worst-case identity plus full 4096 log fits in 4194");

        char guard[4];
        guard[0] = 'Z';
        CHECK(formatLogsWithIdentity(nullptr, 64, "1.11.4", "6a4252f",
                                     "esp32c6", "x") == 0,
              "prepend: null out returns 0");
        CHECK(formatLogsWithIdentity(guard, 0, "1.11.4", "6a4252f", "esp32c6",
                                     "x") == 0 &&
                  guard[0] == 'Z',
              "prepend: size 0 returns 0 and leaves the buffer untouched");
    }

    const char* commit = firmwareBuildCommit();
    CHECK(commit != nullptr, "case 8: build commit is non-null");
    CHECK(commitIsUnknownOrHex(commit),
          "case 8: build commit is unknown or 4-40 lowercase hex");

    CHECK(std::strcmp(firmwareBoardName(), EXPECT_BOARD) == 0,
          "board name matches EXPECT_BOARD");

    char line[96];
    formatFirmwareLine(line, sizeof(line), "1.11.4", firmwareBuildCommit(),
                       firmwareBoardName());
    std::string s(line);
    CHECK(s.rfind("SpoolSense 1.11.4 (", 0) == 0,
          "case 9: line starts with the version prefix");
    std::string suffix = std::string(") ") + EXPECT_BOARD;
    CHECK(s.size() >= suffix.size() &&
              s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0,
          "case 9: line ends with ) EXPECT_BOARD");

    std::printf("%s: %d failure(s)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
