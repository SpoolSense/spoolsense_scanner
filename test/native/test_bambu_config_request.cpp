// Bambu settings request tests — #387. What POST /api/bambu/config accepts,
// run against the real JSON parser. Built only where a PlatformIO build has
// fetched ArduinoJson (see the Makefile).
#include "BambuConfigRequest.h"
#include <cstdio>
#include <cstring>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

// The answer for one request body: nullptr when it would be saved.
static const char* answer(const char* json, bool storedCode, BambuConfigRequest& out) {
    JsonDocument doc;
    if (deserializeJson(doc, json)) return "Invalid JSON";
    return readBambuConfigRequest(doc.as<JsonVariantConst>(), storedCode, out);
}

static bool refused(const char* json, const char* why) {
    BambuConfigRequest out;
    const char* got = answer(json, true, out);
    return got != nullptr && strcmp(got, why) == 0;
}

int main() {
    printf("=== Bambu config request tests ===\n");
    BambuConfigRequest r;

    CHECK(answer("{\"enabled\":1,\"host\":\"192.168.1.82\",\"serial\":\"01P00A123456789\","
                 "\"access_code\":\"12345678\"}", false, r) == nullptr &&
          r.enabled && !r.skipCheck && strcmp(r.fields.host, "192.168.1.82") == 0 &&
          strcmp(r.fields.serial, "01P00A123456789") == 0 &&
          strcmp(r.fields.accessCode, "12345678") == 0,
          "the page's own body is read in full");
    CHECK(answer("{\"enabled\":true,\"host\":\"p3c.local\",\"serial\":\"X1\",\"skip_check\":true}",
                 true, r) == nullptr && r.enabled && r.skipCheck && r.fields.accessCode[0] == '\0',
          "true, skip_check and a missing access code are accepted");
    CHECK(answer("{\"enabled\":false,\"host\":\"\",\"serial\":\"\"}", false, r) == nullptr &&
          !r.enabled && r.fields.host[0] == '\0',
          "switching off with empty values is an explicit, accepted request");
    CHECK(answer("{\"enabled\":0,\"host\":\"\",\"serial\":\"\",\"skip_check\":false}", false, r) ==
              nullptr && !r.enabled && !r.skipCheck, "0 and skip_check false are accepted");

    // A JSON string can hold a NUL. Read as a C string this host is a valid
    // 192.0.2.10; the request said something else and must not be saved.
    CHECK(refused("{\"enabled\":1,\"host\":\"192.0.2.10\\u0000:8883\",\"serial\":\"EXAMPLE123\","
                  "\"access_code\":\"ABCDEFGH\",\"skip_check\":true}",
                  BambuConfigRules::HOST_ERROR_FORMAT),
          "a NUL inside the host is refused");
    CHECK(refused("{\"enabled\":1,\"host\":\"192.0.2.10\",\"serial\":\"EXAMPLE\\u0000123\","
                  "\"access_code\":\"ABCDEFGH\"}", BambuConfigRules::SERIAL_ERROR),
          "a NUL inside the serial is refused");
    CHECK(refused("{\"enabled\":1,\"host\":\"192.0.2.10\",\"serial\":\"EXAMPLE123\","
                  "\"access_code\":\"ABCD\\u0000EFGH\"}", BambuConfigRules::ACCESS_CODE_ERROR),
          "a NUL inside the access code is refused");
    CHECK(refused("{\"enabled\":0,\"host\":\"\\u0000\",\"serial\":\"\"}",
                  BambuConfigRules::HOST_ERROR_FORMAT),
          "a host that is only a NUL is not an empty host");

    // A body the scanner does not fully understand must not turn into "link
    // off, host and serial empty": that wipes a working setup.
    CHECK(refused("[]", "Request body must be a JSON object") &&
          refused("null", "Request body must be a JSON object") &&
          refused("\"text\"", "Request body must be a JSON object") &&
          refused("42", "Request body must be a JSON object"),
          "a body that is not an object is refused");
    CHECK(refused("{}", "enabled is required and must be true, false, 0 or 1"),
          "an empty object is refused");
    {
        const char* bad[] = {"\"true\"", "\"1\"", "2", "-1", "1.5", "null", "[]", "{}"};
        bool ok = true;
        for (const char* value : bad) {
            char json[128];
            snprintf(json, sizeof(json), "{\"enabled\":%s,\"host\":\"\",\"serial\":\"\"}", value);
            ok = ok && refused(json, "enabled is required and must be true, false, 0 or 1");
        }
        CHECK(ok, "enabled of the wrong type or value is refused");
    }
    CHECK(refused("{\"enabled\":0,\"serial\":\"\"}", "host is required and must be a string") &&
          refused("{\"enabled\":0,\"host\":null,\"serial\":\"\"}",
                  "host is required and must be a string") &&
          refused("{\"enabled\":0,\"host\":19216801,\"serial\":\"\"}",
                  "host is required and must be a string"),
          "a missing or non-string host is refused");
    CHECK(refused("{\"enabled\":0,\"host\":\"\"}", "serial is required and must be a string") &&
          refused("{\"enabled\":0,\"host\":\"\",\"serial\":123}",
                  "serial is required and must be a string"),
          "a missing or non-string serial is refused");
    CHECK(refused("{\"enabled\":0,\"host\":\"\",\"serial\":\"\",\"access_code\":12345678}",
                  "access_code must be a string") &&
          refused("{\"enabled\":0,\"host\":\"\",\"serial\":\"\",\"access_code\":null}",
                  "access_code must be a string"),
          "a non-string access code is refused");
    CHECK(refused("{\"enabled\":0,\"host\":\"\",\"serial\":\"\",\"skip_check\":\"true\"}",
                  "skip_check must be true or false") &&
          refused("{\"enabled\":0,\"host\":\"\",\"serial\":\"\",\"skip_check\":1}",
                  "skip_check must be true or false"),
          "a skip_check that is not a boolean is refused");

    // The field rules still apply behind the type checks, skip_check or not.
    CHECK(refused("{\"enabled\":1,\"host\":\"192l168.1.82\",\"serial\":\"X1\","
                  "\"access_code\":\"12345678\",\"skip_check\":true}",
                  BambuConfigRules::HOST_ERROR_NOT_AN_IP),
          "skip_check does not let a bad address through");
    {
        char json[256];
        snprintf(json, sizeof(json), "{\"enabled\":0,\"host\":\"%.64s\",\"serial\":\"\"}",
                 "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
        CHECK(refused(json, BambuConfigRules::HOST_ERROR_FORMAT),
              "a 64 character host is refused, not cut");
    }

    printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "ALL PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
