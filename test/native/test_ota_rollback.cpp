// OTA rollback decisions (#368): when a new image may be confirmed, and when
// the boot records show that the last update was rolled back.
#include "OtaRollback.h"
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

static int failures = 0;
#define CHECK(c, name) do { if (c) std::printf("  PASS  %s\n", name); else { std::printf("  FAIL  %s\n", name); failures++; } } while (0)

// esp_ota_img_states_t values (esp_flash_partitions.h).
static const uint32_t ST_NEW = 0x0;
static const uint32_t ST_PENDING = 0x1;
static const uint32_t ST_VALID = 0x2;
static const uint32_t ST_INVALID = 0x3;
static const uint32_t ST_ABORTED = 0x4;
static const uint32_t ST_UNDEFINED = 0xFFFFFFFFu;

static OtaBootRecord rec(bool valid, uint32_t seq, uint32_t state) {
    OtaBootRecord r = {valid, seq, state};
    return r;
}

static std::string readFile(const char* path) {
    std::ifstream in(path);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

static int countOf(const std::string& text, const char* needle) {
    int n = 0;
    for (size_t pos = text.find(needle); pos != std::string::npos; pos = text.find(needle, pos + 1)) {
        n++;
    }
    return n;
}

int main() {
    std::printf("=== OTA rollback tests ===\n");

    CHECK(OTA_STATE_PENDING_VERIFY == ST_PENDING && OTA_STATE_INVALID == ST_INVALID &&
          OTA_STATE_ABORTED == ST_ABORTED, "state constants match esp_ota_img_states_t");

    // otaBootHealthy(scanTaskStarted, webServerStarted, wifiConnected, apActive)
    CHECK(otaBootHealthy(true, true, true, false), "scan + web + WiFi is healthy");
    CHECK(otaBootHealthy(true, true, false, true), "scan + web + AP setup mode is healthy");
    CHECK(otaBootHealthy(true, true, true, true), "scan + web + both networks is healthy");
    CHECK(!otaBootHealthy(false, true, true, false), "no scan task is not healthy");
    CHECK(!otaBootHealthy(true, false, true, false), "no web server is not healthy");
    CHECK(!otaBootHealthy(true, true, false, false), "no WiFi and no AP is not healthy");
    CHECK(!otaBootHealthy(false, false, true, true), "network alone is not healthy");
    int healthyCount = 0;
    for (int bits = 0; bits < 16; bits++) {
        if (otaBootHealthy((bits & 8) != 0, (bits & 4) != 0, (bits & 2) != 0, (bits & 1) != 0)) {
            healthyCount++;
        }
    }
    CHECK(healthyCount == 3, "exactly 3 of the 16 input combinations are healthy");

    // otaVerifyAction(stateKnown, runningState, healthy)
    CHECK(otaVerifyAction(true, ST_PENDING, true) == OtaVerifyAction::Confirm,
          "pending image on a healthy boot is confirmed");
    CHECK(otaVerifyAction(true, ST_PENDING, false) == OtaVerifyAction::Withhold,
          "pending image on an unhealthy boot is withheld");
    CHECK(otaVerifyAction(false, ST_PENDING, true) == OtaVerifyAction::None,
          "unknown state is never confirmed");
    CHECK(otaVerifyAction(false, ST_PENDING, false) == OtaVerifyAction::None,
          "unknown state is never withheld");
    CHECK(otaVerifyAction(true, ST_VALID, true) == OtaVerifyAction::None,
          "confirmed image needs nothing");
    CHECK(otaVerifyAction(true, ST_VALID, false) == OtaVerifyAction::None,
          "confirmed image is not re-judged on a bad boot");
    CHECK(otaVerifyAction(true, ST_UNDEFINED, true) == OtaVerifyAction::None,
          "USB-flashed image needs nothing");
    CHECK(otaVerifyAction(true, ST_NEW, true) == OtaVerifyAction::None,
          "NEW state is left to the bootloader");
    CHECK(otaVerifyAction(true, ST_ABORTED, true) == OtaVerifyAction::None,
          "aborted state is not confirmed");
    CHECK(otaVerifyAction(true, ST_INVALID, false) == OtaVerifyAction::None,
          "invalid state is not withheld");

    // otaUpdateAllowed(stateKnown, runningState)
    CHECK(!otaUpdateAllowed(true, ST_PENDING),
          "update refused while the running image is pending verification");
    CHECK(otaUpdateAllowed(true, ST_NEW), "update allowed for a NEW image");
    CHECK(otaUpdateAllowed(true, ST_VALID), "update allowed after confirmation");
    CHECK(otaUpdateAllowed(true, ST_INVALID), "update allowed for an INVALID image");
    CHECK(otaUpdateAllowed(true, ST_ABORTED), "update allowed for an ABORTED image");
    CHECK(otaUpdateAllowed(true, ST_UNDEFINED), "update allowed for a USB-flashed image");
    CHECK(otaUpdateAllowed(false, ST_PENDING), "unknown state allows the update");
    CHECK(otaUpdateAllowed(false, ST_UNDEFINED), "unknown state with undefined value allows it");

    // otaLastUpdateRolledBack(a, b)
    const OtaBootRecord blank = rec(false, 0xFFFFFFFFu, ST_UNDEFINED);
    CHECK(!otaLastUpdateRolledBack(blank, blank), "empty otadata is not a rollback");
    CHECK(!otaLastUpdateRolledBack(rec(true, 1, ST_UNDEFINED), blank),
          "fresh USB flash is not a rollback");
    CHECK(!otaLastUpdateRolledBack(rec(true, 1, ST_UNDEFINED), rec(true, 2, ST_NEW)),
          "installed but not yet booted update is not a rollback");
    CHECK(!otaLastUpdateRolledBack(rec(true, 1, ST_UNDEFINED), rec(true, 2, ST_PENDING)),
          "first boot of an update is not a rollback");
    CHECK(!otaLastUpdateRolledBack(rec(true, 1, ST_UNDEFINED), rec(true, 2, ST_VALID)),
          "confirmed update is not a rollback");
    CHECK(otaLastUpdateRolledBack(rec(true, 1, ST_UNDEFINED), rec(true, 2, ST_ABORTED)),
          "update aborted by the bootloader is a rollback");
    CHECK(otaLastUpdateRolledBack(rec(true, 4, ST_ABORTED), rec(true, 3, ST_VALID)),
          "aborted update in the first record is a rollback");
    CHECK(otaLastUpdateRolledBack(rec(true, 3, ST_VALID), rec(true, 4, ST_INVALID)),
          "update marked invalid is a rollback");
    CHECK(!otaLastUpdateRolledBack(rec(true, 4, ST_ABORTED), rec(true, 5, ST_VALID)),
          "old failure under a newer confirmed update is not a rollback");
    CHECK(!otaLastUpdateRolledBack(rec(true, 5, ST_PENDING), rec(true, 4, ST_ABORTED)),
          "old failure under a newer first boot is not a rollback");
    CHECK(!otaLastUpdateRolledBack(rec(true, 3, ST_VALID), rec(false, 4, ST_ABORTED)),
          "newest record with a bad CRC is ignored");
    CHECK(otaLastUpdateRolledBack(blank, rec(true, 2, ST_ABORTED)),
          "a failed update as the only record is a rollback");
    CHECK(otaLastUpdateRolledBack(rec(true, 4, ST_ABORTED), rec(true, 5, ST_ABORTED)),
          "two failed updates are a rollback");

    // Source contract for the parts only hardware can prove.
    const std::string mainCpp = readFile("../../src/main.cpp");
    CHECK(!mainCpp.empty(), "src/main.cpp is readable");
    CHECK(countOf(mainCpp, "extern \"C\" bool verifyRollbackLater() { return true; }") == 1,
          "main.cpp defers confirmation with a C-linkage verifyRollbackLater");
    CHECK(countOf(mainCpp, "esp_ota_mark_app_valid_cancel_rollback()") == 1,
          "main.cpp confirms the image in exactly one place");
    const size_t webStart = mainCpp.find(
        "webServerStarted = WebServerManager::getInstance().begin(g_apModeActive);");
    const size_t bootCheck = mainCpp.find(
        "checkOtaBoot(otaBootHealthy(nfcReady, webServerStarted, wifiConnected, g_apStartedOk));");
    const size_t setupDone = mainCpp.find("=== Setup complete ===");
    CHECK(webStart != std::string::npos && bootCheck != std::string::npos &&
          setupDone != std::string::npos && webStart < bootCheck && bootCheck < setupDone,
          "the boot check runs after the web server start and before setup ends");
    CHECK(countOf(mainCpp, "g_apStartedOk = WiFi.softAP(g_apSSID);") == 1,
          "startAPMode captures the softAP result for the health check");

    // Both OTA entrypoints in WebServerManager refuse while pending.
    const std::string wsmCpp = readFile("../../src/WebServerManager.cpp");
    CHECK(!wsmCpp.empty(), "src/WebServerManager.cpp is readable");
    CHECK(countOf(wsmCpp, "if (otaRunningImagePending())") == 2,
          "chunk upload and URL entrypoints both guard the pending state");

    std::printf("%s: %d failure(s)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
