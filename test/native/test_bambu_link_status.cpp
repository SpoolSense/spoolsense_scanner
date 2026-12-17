// Printer link status tests — #387. Each setup mistake must read differently.
#include "BambuLinkStatus.h"
#include <cstdio>
#include <cstring>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

using BambuLinkStatus::Input;
using BambuLinkStatus::Level;

static bool is(const Input& in, Level level, const char* part) {
    const BambuLinkStatus::View v = BambuLinkStatus::describe(in);
    return v.level == level && strstr(v.text, part) != nullptr;
}

int main() {
    printf("=== Bambu link status tests ===\n");

    Input in = {};
    CHECK(is(in, Level::Off, "is off"), "a link that is not switched on reads as off, whatever the counters say");

    in.enabled = true;
    CHECK(is(in, Level::Waiting, "Connecting"), "before the first attempt it is connecting");

    in.failures = 1; in.mqttState = -2;
    CHECK(is(in, Level::Problem, "Cannot reach"), "a failed connect points at the address and the power");
    in.mqttState = -4;
    CHECK(is(in, Level::Problem, "Cannot reach"), "a timed-out connect reads the same");

    in.mqttState = 5;
    CHECK(is(in, Level::Problem, "access code"), "state 5 points at the access code");
    in.mqttState = 4;
    CHECK(is(in, Level::Problem, "access code"), "state 4 points at the access code");

    in = {}; in.enabled = true; in.connected = true; in.connects = 1;
    in.msSinceConnect = BambuLinkStatus::FIRST_MESSAGE_GRACE_MS - 1;
    CHECK(is(in, Level::Waiting, "first status"), "right after the login it waits for the first status");
    in.msSinceConnect = BambuLinkStatus::FIRST_MESSAGE_GRACE_MS;
    CHECK(is(in, Level::Problem, "serial number"), "a login that stays silent points at the serial number");

    in.messages = 10; in.msSinceLastMessage = BambuLinkStatus::SILENCE_LIMIT_MS;
    CHECK(is(in, Level::Good, "sending its status"), "fresh status reads as good");
    in.msSinceLastMessage = BambuLinkStatus::SILENCE_LIMIT_MS + 1;
    CHECK(is(in, Level::Problem, "stopped sending"), "status that stopped is a problem, not good");

    in = {}; in.enabled = true; in.connects = 3; in.failures = 1; in.mqttState = -3; in.messages = 500;
    CHECK(is(in, Level::Waiting, "dropped"), "a lost connection that worked before is retrying, not a setup problem");

    in = {}; in.enabled = true; in.linkStartFailed = true;
    CHECK(is(in, Level::Problem, "printer link is not running (out of memory)"),
          "a link that could not start says so instead of connecting for ever");
    in.linkStartFailed = false; in.trackingStartFailed = true; in.connected = true; in.connects = 1;
    in.messages = 10;
    CHECK(is(in, Level::Problem, "Print tracking is not running (out of memory)"),
          "a connected link whose print tracking did not start is a problem, not good");
    in.enabled = false;
    CHECK(is(in, Level::Off, "is off"), "a start failure of a link that is off reads as off");

    CHECK(strcmp(BambuLinkStatus::levelName(Level::Good), "good") == 0 &&
          strcmp(BambuLinkStatus::levelName(Level::Waiting), "waiting") == 0 &&
          strcmp(BambuLinkStatus::levelName(Level::Problem), "problem") == 0 &&
          strcmp(BambuLinkStatus::levelName(Level::Off), "off") == 0, "level names for the page");

    printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
