// Bambu printer settings rules — #387. What the settings API and the NVS read
// accept for the printer host, serial number and LAN access code.
#include "BambuConfigRules.h"
#include <cstdio>
#include <cstring>
#include <string>

using namespace BambuConfigRules;

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

static bool same(const char* got, const char* want) {
    return got != nullptr && strcmp(got, want) == 0;
}

int main() {
    printf("=== Bambu config rules tests ===\n");

    CHECK(hostValid("192.168.1.82"), "an IPv4 address is a host");
    CHECK(hostValid("bambu-p1s.local") && hostValid("P1S_Garage"), "a host name is a host");
    CHECK(!hostValid("") && !hostValid(nullptr), "an empty host is refused");
    CHECK(!hostValid("http://192.168.1.82"), "a URL is refused");
    CHECK(!hostValid("192.168.1.82:8883"), "a port is refused");
    CHECK(!hostValid("192.168.1.82/"), "a path is refused");
    CHECK(!hostValid("192.168.1.82 ") && !hostValid(" printer"), "spaces are refused");
    CHECK(!hostValid(".printer") && !hostValid("printer.") && !hostValid("-printer") &&
          !hostValid("printer-"), "a host cannot start or end with a dot or hyphen");
    CHECK(hostValid(std::string(63, 'a').c_str()), "a 63 character host fits");
    CHECK(!hostValid(std::string(64, 'a').c_str()), "a 64 character host is refused, not cut");
    CHECK(!hostValid("a..b"), "a name with an empty part is refused");

    // A slip in an IP address must not pass as a host name. 192l168.1.82 was
    // typed on a real board, saved, and failed 18 seconds later as a DNS error.
    {
        const char* names[] = {"printer", "p3c.local", "bambu-p3c.lan", "3dprinter.local",
                               "p1s-01.lan", "192-168-1-82.lan"};
        bool ok = true;
        for (const char* h : names) ok = ok && hostError(h) == nullptr;
        CHECK(ok, "host names are still accepted");

        const char* addresses[] = {"192.168.1.82", "10.0.0.1", "0.0.0.0", "255.255.255.255"};
        ok = true;
        for (const char* h : addresses) ok = ok && hostError(h) == nullptr;
        CHECK(ok, "complete IP addresses are accepted");

        CHECK(same(hostError("192l168.1.82"), HOST_ERROR_NOT_AN_IP),
              "a letter in place of the first dot is refused");
        CHECK(same(hostError("192.168.l.82"), HOST_ERROR_NOT_AN_IP),
              "a letter in place of a number is refused");
        CHECK(same(hostError("192.168.1"), HOST_ERROR_NOT_AN_IP), "three numbers are refused");
        CHECK(same(hostError("192.168.1.82.5"), HOST_ERROR_NOT_AN_IP), "five numbers are refused");
        CHECK(same(hostError("192.168.1.999"), HOST_ERROR_NOT_AN_IP) &&
              same(hostError("192.168.1.256"), HOST_ERROR_NOT_AN_IP),
              "a number over 255 is refused");
        CHECK(same(hostError("192..168.1"), HOST_ERROR_NOT_AN_IP), "an empty number is refused");
        CHECK(same(hostError("1921681.82"), HOST_ERROR_NOT_AN_IP), "missing dots are refused");
        CHECK(same(hostError("192.168.1.0082"), HOST_ERROR_NOT_AN_IP),
              "a number of more than three digits is refused");
        CHECK(same(hostError("192.168.1."), HOST_ERROR_NOT_AN_IP) &&
              same(hostError(".168.1.82"), HOST_ERROR_NOT_AN_IP) &&
              same(hostError("."), HOST_ERROR_NOT_AN_IP),
              "an address cut off at a dot gets the IP address message");
        CHECK(same(hostError("12345"), HOST_ERROR_NOT_AN_IP) &&
              same(hostError("printer.5"), HOST_ERROR_NOT_AN_IP),
              "anything ending in a number must be a whole IP address");
        CHECK(same(hostError("192.168.01.82"), HOST_ERROR_LEADING_ZERO) &&
              same(hostError("192.168.1.082"), HOST_ERROR_LEADING_ZERO) &&
              same(hostError("00.0.0.0"), HOST_ERROR_LEADING_ZERO),
              "leading zeros are refused with their own message");
        CHECK(same(hostError("192.168.01"), HOST_ERROR_NOT_AN_IP),
              "an incomplete address is reported before its leading zero");
        CHECK(same(hostError("http://192.168.1.82"), HOST_ERROR_FORMAT) &&
              same(hostError("my printer"), HOST_ERROR_FORMAT) &&
              same(hostError(""), HOST_ERROR_FORMAT),
              "anything else keeps the general message");
        // Not caught by the rule: a slip in the last part still reads as a
        // name. The reachability test on save is what stops this one.
        CHECK(hostError("192.168.1.8l") == nullptr, "192.168.1.8l reads as a host name");
        CHECK(same(updateError(false, "192l168.1.82", "", "", false), HOST_ERROR_NOT_AN_IP),
              "a bad address is refused with the IP address message on save");
    }

    CHECK(serialValid("01P00A123456789"), "a Bambu serial is accepted");
    CHECK(!serialValid("") && !serialValid(nullptr), "an empty serial is refused");
    CHECK(!serialValid("01P00A/1234") && !serialValid("01P00A+1234") && !serialValid("01P00A#1234"),
          "MQTT topic characters are refused in a serial");
    CHECK(!serialValid("01P00A 1234") && !serialValid("01P00A-1234"), "only letters and digits");
    CHECK(serialValid(std::string(31, '7').c_str()), "a 31 character serial fits");
    CHECK(!serialValid(std::string(32, '7').c_str()), "a 32 character serial is refused, not cut");

    CHECK(accessCodeValid("12345678") && accessCodeValid("a1B2c3D4"), "an access code is accepted");
    CHECK(accessCodeValid("!~{}\"\\<>"), "printable punctuation is accepted");
    CHECK(!accessCodeValid("") && !accessCodeValid(nullptr), "an empty access code is refused");
    CHECK(!accessCodeValid("1234 5678") && !accessCodeValid("12345678\n") &&
          !accessCodeValid("12345678\t"), "whitespace is refused in an access code");
    CHECK(!accessCodeValid("1234\x7f" "567") && !accessCodeValid("1234\xc3\xa9"),
          "control and non-ASCII bytes are refused");
    CHECK(accessCodeValid(std::string(15, 'x').c_str()), "a 15 character access code fits");
    CHECK(!accessCodeValid(std::string(16, 'x').c_str()),
          "a 16 character access code is refused, not cut");

    CHECK(boundedLength("abc", 3) == 3 && boundedLength("abcd", 3) == 0 &&
          boundedLength("", 3) == 0 && boundedLength(nullptr, 3) == 0,
          "boundedLength is 0 for empty, null and over-long input");

    CHECK(updateError(false, "", "", "", false) == nullptr,
          "a disabled link can be saved empty");
    CHECK(updateError(true, "192.168.1.82", "01P00A123456789", "12345678", false) == nullptr,
          "a complete update can be enabled");
    CHECK(updateError(true, "192.168.1.82", "01P00A123456789", "", true) == nullptr,
          "an empty access code keeps the stored one");
    CHECK(updateError(true, "192.168.1.82", "01P00A123456789", "", false) != nullptr,
          "enabling without any access code is refused");
    CHECK(updateError(true, "", "01P00A123456789", "12345678", false) != nullptr &&
          updateError(true, "192.168.1.82", "", "12345678", false) != nullptr,
          "enabling without a host or a serial is refused");
    CHECK(updateError(false, "http://printer", "", "", false) != nullptr &&
          updateError(false, "", "bad/serial", "", false) != nullptr &&
          updateError(false, "", "", "bad code", false) != nullptr,
          "a bad value is refused even while the link is off");
    CHECK(updateError(false, std::string(64, 'a').c_str(), "", "", false) != nullptr &&
          updateError(false, "", std::string(32, '7').c_str(), "", false) != nullptr &&
          updateError(false, "", "", std::string(16, 'x').c_str(), true) != nullptr,
          "an over-long value is refused in every field");
    CHECK(updateError(false, nullptr, nullptr, nullptr, false) == nullptr,
          "null fields count as empty");

    // sendError() escapes the message into a 192 byte buffer next to a JSON
    // wrapper; a longer message would reach the page cut off.
    {
        const char* messages[] = {
            HOST_ERROR_FORMAT,
            HOST_ERROR_NOT_AN_IP,
            HOST_ERROR_LEADING_ZERO,
            updateError(false, "http://printer", "", "", false),
            updateError(false, "", "bad/serial", "", false),
            updateError(false, "", "", "bad code", false),
            updateError(true, "", "", "", false),
        };
        bool fit = true;
        for (const char* m : messages) fit = fit && m && strlen(m) <= 150;
        CHECK(fit, "every error message fits the API error buffer");
    }

    printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "ALL PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
