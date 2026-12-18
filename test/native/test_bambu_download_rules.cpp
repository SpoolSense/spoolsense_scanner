// Print file download rules — #388. Only an https link to a named host is
// fetched, and every range answer must say it holds the bytes asked for.
#include "BambuDownloadRules.h"
#include <cstdio>
#include <string>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

using namespace BambuDownloadRules;

static void testUrls() {
    struct Case {
        const char* url;
        bool usable;
    };
    const Case CASES[] = {
        {"https://s3.us-west-2.amazonaws.com/or-cloud-upload-prod/1/x.3mf?X-Amz-Signature=ab", true},
        {"https://public-cdn.bblmw.com/file.3mf", true},
        {"https://example.com", true},
        {"https://example.com:443/a", true},
        {"https://example.com/a?q=1", true},
        {"https://example.com:443/a?q=1", true},
        {"https://example.com?q=1", false},
        {"https://example.com:443?q=1", false},
        {"https://example.com#x", false},
        {"https://example.com/a#x", false},
        {"https://example.com/a?q=1#x", false},
        {"https://xn--bcher-kva.example/a", true},
        {"https://localhost/a", true},
        {"https://a-b.c-d.example/a", true},
        {"http://example.com/a", false},
        {"HTTPS://example.com/a", false},
        {"ftp://192.168.1.82/cache/a.3mf", false},
        {"file:///sdcard/a.3mf", false},
        {"https://192.168.1.82/a.3mf", false},
        {"https://10.0.0.1:8080/a", false},
        {"https://3232235777/a", false},
        {"https://0x7f.1/a", false},
        {"https://0177.0.0.1/a", false},
        {"https://127.1/a", false},
        {"https://[::1]/a", false},
        {"https://[fe80::1]:443/a", false},
        {"https://user@example.com/a", false},
        {"https://user:pass@example.com/a", false},
        {"https://example.com@10.0.0.1/a", false},
        {"https://example.com:/a", false},
        {"https://example.com:0/a", false},
        {"https://example.com:65536/a", false},
        {"https://example.com:80x/a", false},
        {"https:///a", false},
        {"https://", false},
        {"https://.example.com/a", false},
        {"https://example..com/a", false},
        {"https://example.com./a", false},
        {"https://-example.com/a", false},
        {"https://example-.com/a", false},
        {"https://example.com-/a", false},
        {"https://exa mple.com/a", false},
        {"https://exa_mple.com/a", false},
        {"https://example.5com/a", false},
        {"", false},
        {nullptr, false},
    };
    for (const Case& c : CASES) {
        const std::string name = std::string(c.usable ? "usable: " : "refused: ") + (c.url ? c.url : "(null)");
        CHECK(fileUrlUsable(c.url) == c.usable, name.c_str());
    }
    const std::string longLabel = "https://" + std::string(64, 'a') + ".example.com/a";
    CHECK(!fileUrlUsable(longLabel.c_str()), "refused: a label over 63 characters");
    std::string longHost = "https://";
    for (int i = 0; i < 64; i++) longHost += "abc.";
    longHost += "com/a";
    CHECK(!fileUrlUsable(longHost.c_str()), "refused: a host over 253 characters");
}

static void testContentRange() {
    ContentRange r = {};
    CHECK(parseContentRange("bytes 0-99/1000", &r) && r.first == 0 && r.last == 99 && r.total == 1000,
          "a plain range is read");
    CHECK(parseContentRange("bytes 4294967293-4294967294/4294967295", &r) && r.total == 4294967295u,
          "32-bit values are read");
    const char* BAD[] = {
        nullptr, "", "bytes */1000", "bytes 0-99/*", "bytes 0-99", "bytes 0-99/", "bytes -99/1000",
        "bytes 0-/1000", "Bytes 0-99/1000", "bytes  0-99/1000", "bytes 0-99/1000 ", "bytes 0-99/1000x",
        "bytes 100-99/1000", "bytes 0-1000/1000", "bytes 0-99/4294967296", "items 0-99/1000", "bytes 0x0-99/1000",
    };
    for (const char* text : BAD) {
        const std::string name = std::string("refused: ") + (text ? text : "(null)");
        CHECK(!parseContentRange(text, &r), name.c_str());
    }
    CHECK(!parseContentRange("bytes 0-99/1000", nullptr), "refused: nowhere to put it");
}

static void testMatches() {
    const ContentRange r = {100, 199, 5000};
    CHECK(answersRange(r, 100, 199, 100), "the asked range with its length matches");
    CHECK(!answersRange(r, 0, 99, 100), "the right length at another offset does not");
    CHECK(!answersRange(r, 100, 200, 101), "a shorter range than asked does not");
    CHECK(!answersRange(r, 100, 199, 99), "a body shorter than the range does not");

    const ContentRange tail = {4000, 4999, 5000};
    CHECK(answersTail(tail, 1000, 1000), "a tail that ends at the last byte matches");
    CHECK(answersTail({0, 299, 300}, 1000, 300), "a file shorter than the tail comes whole");
    CHECK(!answersTail({3999, 4998, 5000}, 1000, 1000), "a tail that stops short of the end does not");
    CHECK(!answersTail(tail, 1000, 999), "a body that differs from the range does not");
    CHECK(!answersTail({3000, 4999, 5000}, 1000, 2000), "more than was asked for does not");
    CHECK(!answersTail({4500, 4999, 5000}, 1000, 500), "less of the tail than was asked for does not");
    CHECK(!answersTail({100, 299, 300}, 1000, 200), "part of a file shorter than the tail does not");
    CHECK(answersTail({0, 999, 1000}, 1000, 1000), "a file exactly as long as the tail comes whole");
}

int main() {
    printf("=== Bambu download rule tests ===\n");
    testUrls();
    testContentRange();
    testMatches();
    printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
