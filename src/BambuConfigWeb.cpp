// Bambu direct mode settings page and API (issue #387). Only the
// esp32s3devkitc_bambu env compiles anything from this file.
#if defined(SPOOLSENSE_BAMBU) && !defined(NATIVE_TEST)

#include "WebServerManager.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <atomic>
#include <new>
#include <esp_ota_ops.h>

#include "gen/WebAssetsGz.h"
#include "BambuConfigRequest.h"
#include "BambuConfigRules.h"
#include "BambuLink.h"
#include "BambuLinkStatus.h"
#include "BambuManager.h"
#include "ConfigurationManager.h"
#include "DiagnosticsManager.h"
#include "NFCManager.h"
#include "TaskUtils.h"

// App slot size of partitions.csv, the table of the plain S3 build. It is
// frozen by the installed base, and partitions_16mb_bambu.csv is larger.
static constexpr uint32_t PLAIN_APP_SLOT_BYTES = 0x1E0000;

// False when this image runs from a plain-S3-sized slot: it was uploaded on
// the Update page of a scanner that was flashed with the plain build. OTA
// never rewrites the partition table, so such a scanner keeps 1.92 MB slots
// and stops taking updates once this build outgrows them. Only a USB flash
// fixes it, so the settings page says so.
static bool flashLayoutOk() {
    const esp_partition_t* running = esp_ota_get_running_partition();
    return !running || running->size > PLAIN_APP_SLOT_BYTES;
}

// ---------------------------------------------------------------------------
// Reachability check before saving
// ---------------------------------------------------------------------------
// A mistyped address used to be saved and only failed after the reboot, as a
// quiet DNS error in the log. Before the link is switched on, the save now
// asks whether anything answers on the printer's MQTT port. It is one plain
// TCP connect that is closed at once: no TLS, no MQTT, and the access code is
// not sent anywhere.

static constexpr uint16_t PRINTER_MQTT_PORT = 8883;
static constexpr int32_t PROBE_CONNECT_TIMEOUT_MS = 3000;
// The web server is single threaded: while the handler waits, no other page
// or API call is served. This is the whole wait, name lookup included.
static constexpr uint32_t PROBE_DEADLINE_MS = 4500;
static constexpr uint32_t PROBE_TASK_STACK_BYTES = 6144;

enum class ProbeResult : uint8_t { REACHABLE, NAME_NOT_FOUND, NO_ANSWER, NOT_STARTED };

// The lookup of a name nobody answers for blocks for many seconds and cannot
// be cancelled, so it runs in a task of its own and the handler waits for it
// with a deadline. Both sides hold the probe; whichever lets go last frees it.
struct PrinterProbe {
    char host[BambuConfigRules::HOST_MAX_LEN + 1];
    SemaphoreHandle_t done;
    std::atomic<uint8_t> owners;
    // Set once the name has an address, so that a probe cut off at the
    // deadline can still say which half it was stuck in.
    std::atomic<bool> lookedUp;
    ProbeResult result;
};

static void releaseProbe(PrinterProbe* probe) {
    if (probe->owners.fetch_sub(1) == 1) {
        vSemaphoreDelete(probe->done);
        delete probe;
    }
}

static ProbeResult connectToPrinter(PrinterProbe* probe) {
    IPAddress address;
    // hostByName() returns 1 for an address and the resolver's error code,
    // which is not 0, for a name nobody knows.
    if (WiFi.hostByName(probe->host, address) != 1) {
        return ProbeResult::NAME_NOT_FOUND;
    }
    probe->lookedUp = true;
    WiFiClient client;
    const bool answered = client.connect(address, PRINTER_MQTT_PORT, PROBE_CONNECT_TIMEOUT_MS);
    client.stop();
    return answered ? ProbeResult::REACHABLE : ProbeResult::NO_ANSWER;
}

static void printerProbeTask(void* param) {
    PrinterProbe* probe = static_cast<PrinterProbe*>(param);
    // connectToPrinter() has returned, and destroyed its client, before
    // vTaskDelete(): that call never unwinds the stack.
    probe->result = connectToPrinter(probe);
    xSemaphoreGive(probe->done);
    releaseProbe(probe);
    vTaskDelete(nullptr);
}

// Blocks for at most PROBE_DEADLINE_MS. A probe that is still running then
// finishes on its own; it counts as a name that was not found while the
// lookup is still out, and as no answer after that.
static ProbeResult probePrinter(const char* host) {
    PrinterProbe* probe = new (std::nothrow) PrinterProbe();
    if (!probe) return ProbeResult::NOT_STARTED;
    probe->done = xSemaphoreCreateBinary();
    if (!probe->done) {
        delete probe;
        return ProbeResult::NOT_STARTED;
    }
    strncpy(probe->host, host, sizeof(probe->host) - 1);
    probe->host[sizeof(probe->host) - 1] = '\0';
    probe->owners = 2;
    probe->lookedUp = false;
    probe->result = ProbeResult::NO_ANSWER;

    TaskHandle_t task = nullptr;
    const BaseType_t created = xTaskCreate(printerProbeTask, "bambu_probe", PROBE_TASK_STACK_BYTES,
                                           probe, 1, &task);
    if (!taskCreationSucceeded(created, &task)) {
        vSemaphoreDelete(probe->done);
        delete probe;
        return ProbeResult::NOT_STARTED;
    }

    ProbeResult result;
    if (xSemaphoreTake(probe->done, pdMS_TO_TICKS(PROBE_DEADLINE_MS)) == pdTRUE) {
        result = probe->result;
    } else {
        result = probe->lookedUp ? ProbeResult::NO_ANSWER : ProbeResult::NAME_NOT_FOUND;
    }
    releaseProbe(probe);
    return result;
}

// True when something answers at host. Otherwise reason holds what the page
// shows; host is safe to print, BambuConfigRules has already limited it to
// letters, digits, dots, hyphens and underscores.
static bool printerAnswers(const char* host, char* reason, size_t cap) {
    if (WiFi.status() != WL_CONNECTED) {
        snprintf(reason, cap,
                 "This scanner is not connected to your WiFi, so the printer could not be checked.");
        return false;
    }

    const ProbeResult result = probePrinter(host);
    switch (result) {
        case ProbeResult::REACHABLE:
            Serial.printf("WebServerManager: Bambu printer answers at %s\n", host);
            return true;
        case ProbeResult::NAME_NOT_FOUND:
            snprintf(reason, cap,
                     "The name %s was not found on your network. Check the spelling, or use the "
                     "printer's IP address.", host);
            break;
        case ProbeResult::NOT_STARTED:
            snprintf(reason, cap,
                     "The scanner could not check the printer right now. Try again in a moment.");
            break;
        case ProbeResult::NO_ANSWER:
        default:
            snprintf(reason, cap,
                     "No printer answers at %s. Check the address, and that the printer is on and "
                     "on the same network.", host);
            break;
    }
    Serial.printf("WebServerManager: Bambu printer check failed for %s (%u)\n", host,
                  static_cast<unsigned>(result));
    return false;
}

void WebServerManager::handleBambuConfigPage() {
    sendGzip(200, "text/html", BAMBU_CONFIG_HTML_GZ, BAMBU_CONFIG_HTML_GZ_LEN);
}

void WebServerManager::handleApiGetBambuConfig() {
    auto& config = ConfigurationManager::getInstance();
    BambuConfigUpdate cfg;
    config.getBambuConfig(cfg);

    JsonDocument doc;
    doc["enabled"] = cfg.enabled;
    doc["host"] = cfg.host;
    doc["serial"] = cfg.serial;
    // The access code never leaves the scanner, same as the passwords in /api/config
    doc["access_code_set"] = config.hasBambuAccessCode();
    doc["flash_layout_ok"] = flashLayoutOk();

    String body;
    serializeJson(doc, body);
    _server.send(200, "application/json", body);
}

void WebServerManager::handleApiGetBambuStatus() {
    const BambuLink::Stats stats = BambuLink::getInstance().stats();
    const uint32_t now = millis();
    BambuLinkStatus::Input in = {};
    in.enabled = ConfigurationManager::getInstance().isBambuEnabled();
    in.linkStartFailed = BambuLink::getInstance().startFailed();
    in.trackingStartFailed = BambuManager::getInstance().startFailed();
    in.connected = stats.connected;
    in.mqttState = stats.mqttState;
    in.connects = stats.connects;
    in.failures = stats.failures;
    in.messages = stats.messages;
    in.msSinceConnect = now - stats.connectedAtMs;
    in.msSinceLastMessage = now - stats.lastMessageMs;
    const BambuLinkStatus::View view = BambuLinkStatus::describe(in);

    JsonDocument doc;
    doc["level"] = BambuLinkStatus::levelName(view.level);
    doc["text"] = view.text;
    doc["connected"] = stats.connected;
    doc["messages"] = stats.messages;

    static const char* const PHASES[] = {"idle", "fetching", "tracking", "no_table", "done"};
    // About 1 KB and 2 KB: off the web server's stack. One call, so the grams
    // and the active tray come from the same moment.
    static BambuManager::Snapshot job;
    static BambuManager::TrayView views[BambuScreenState::MAX_TRAYS];
    BambuManager::StagedView stagedSpool;
    const size_t viewCount =
        BambuManager::getInstance().status(job, views, BambuScreenState::MAX_TRAYS, &stagedSpool);
    JsonObject print = doc["print"].to<JsonObject>();
    print["phase"] = PHASES[static_cast<uint8_t>(job.phase)];
    print["untracked"] = job.printRunningUntracked;
    print["name"] = job.name;
    print["layer"] = job.layer;
    print["total_layers"] = job.totalLayers;
    print["unmapped_g"] = job.unmappedGrams;
    if (job.error[0]) print["error"] = job.error;
    JsonArray trays = print["trays"].to<JsonArray>();
    for (size_t i = 0; i < job.trayCount; i++) {
        JsonObject tray = trays.add<JsonObject>();
        tray["ams"] = job.trays[i].slot.ams;
        tray["slot"] = job.trays[i].slot.slot + 1;
        tray["grams"] = job.trays[i].grams;
    }

    doc["trays_omitted"] = job.traysOmitted;
    if (stagedSpool.staged) {
        JsonObject staged = doc["staged"].to<JsonObject>();
        staged["uid"] = stagedSpool.uid;
        staged["type"] = stagedSpool.type;
        staged["seconds_left"] = stagedSpool.secondsLeft;
    } else {
        doc["staged"] = nullptr;
    }
    JsonArray printerTrays = doc["printer_trays"].to<JsonArray>();
    for (size_t i = 0; i < viewCount; i++) {
        const BambuScreenTray& seen = views[i].tray;
        JsonObject tray = printerTrays.add<JsonObject>();
        tray["ams"] = seen.ams;
        tray["slot"] = seen.slot + 1;
        tray["present"] = seen.present;
        tray["type"] = seen.type;
        char color[7] = "";
        if (seen.hasColor) snprintf(color, sizeof(color), "%02X%02X%02X", seen.color[0], seen.color[1], seen.color[2]);
        tray["color"] = color;
        tray["active"] = seen.active;
        tray["uid"] = views[i].uid;
        tray["spoolman_id"] = views[i].spoolmanId;
        tray["grams_left"] = seen.gramsLeft;
        tray["spool_type"] = seen.spoolType;
        char spoolColor[7] = "";
        if (seen.spoolHasColor) {
            snprintf(spoolColor, sizeof(spoolColor), "%02X%02X%02X", seen.spoolColor[0], seen.spoolColor[1],
                     seen.spoolColor[2]);
        }
        tray["spool_color"] = spoolColor;
        JsonArray mismatch = tray["mismatch"].to<JsonArray>();
        if (seen.materialMismatch) mismatch.add("material");
        if (seen.colorMismatch) mismatch.add("color");
    }

    // A document cut short by a failed allocation would show missing trays
    // as the printer's real state. The String writer counts bytes it could
    // not append, so the body itself is measured.
    const size_t expected = measureJson(doc);
    String body;
    serializeJson(doc, body);
    if (doc.overflowed() || expected == 0 || body.length() != expected) {
        sendError(500, "The printer status did not fit in memory. Try again.");
        return;
    }
    _server.send(200, "application/json", body);
}

void WebServerManager::handleApiPostBambuConfig() {
    // A save reboots the scanner, and the check below opens a socket: neither
    // belongs in the middle of a firmware download.
    if (otaStandDown503()) return;
    // The self-test holds the reader; a save restarts the scanner under it.
    if (DiagnosticsManager::getInstance().isActive()) {
        sendError(409, "A self-test is running. Finish or cancel it, then save again.");
        return;
    }

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, jsonBody());
    if (err) {
        sendError(400, "Invalid JSON");
        return;
    }

    // Read strictly and with real string lengths, before anything is copied
    // into fixed buffers: a wrong type, a missing field, an over-long value
    // or a NUL inside a string is refused here, never defaulted or cut to fit.
    auto& config = ConfigurationManager::getInstance();
    BambuConfigRequest request;
    const char* problem = readBambuConfigRequest(doc.as<JsonVariantConst>(),
                                                 config.hasBambuAccessCode(), request);
    if (problem) {
        sendError(400, problem);
        return;
    }

    // Only when the link is being switched on, and never when the page was
    // told to save anyway: a printer may simply be off during setup.
    if (request.enabled && !request.skipCheck) {
        char reason[192];
        if (!printerAnswers(request.fields.host, reason, sizeof(reason))) {
            JsonDocument reply;
            reply["success"] = false;
            reply["error"] = reason;
            reply["check_failed"] = true;
            String body;
            serializeJson(reply, body);
            _server.send(409, "application/json", body);
            return;
        }
    }

    BambuConfigUpdate update;
    memset(&update, 0, sizeof(update));
    update.enabled = request.enabled ? 1 : 0;
    strncpy(update.host, request.fields.host, sizeof(update.host) - 1);
    strncpy(update.serial, request.fields.serial, sizeof(update.serial) - 1);
    strncpy(update.access_code, request.fields.accessCode, sizeof(update.access_code) - 1);

    if (!config.saveBambuToNVS(update)) {
        sendError(500, "Failed to save config");
        return;
    }

    // Queued tag writes drain first (#107). The scan task then stops at its
    // loop boundary, after any write and readback in progress; it is never
    // suspended mid-write. If it does not stop, the settings stay saved and
    // apply on the next restart. The restart itself waits for the next pass
    // of the main loop, so the results of those writes are settled first.
    NFCManager& nfc = NFCManager::getInstance();
    for (int i = 0; i < 20 && !nfc.isWriteQueueEmpty(); i++) {
        delay(100);
    }
    nfc.requestScanPause();
    if (!nfc.waitForScanPaused(5000) || !nfc.isWriteQueueEmpty()) {
        nfc.resumeScan();
        // Wait until the scan task has left its pause, so a later pause
        // cannot take this one's acknowledgement for its own.
        for (int i = 0; i < 100 && nfc.isScanPaused(); i++) {
            delay(10);
        }
        Serial.println("WebServerManager: Bambu settings saved, tag write still running, not restarting");
        sendError(503, "Settings saved. A tag write is still running, so the scanner did not restart. Restart it to apply them.");
        return;
    }

    Serial.println("WebServerManager: Bambu settings saved, rebooting...");
    _server.send(200, "application/json", "{\"success\":true}");
    _restartPending = true;  // the scan stays paused until then
}

#endif  // SPOOLSENSE_BAMBU && !NATIVE_TEST
