// Bambu direct mode settings page and API (issue #387). Only the
// esp32s3devkitc_bambu env compiles anything from this file.
#if defined(SPOOLSENSE_BAMBU) && !defined(NATIVE_TEST)

#include "WebServerManager.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_ota_ops.h>

#include "gen/WebAssetsGz.h"
#include "BambuConfigRules.h"
#include "ConfigurationManager.h"
#include "NFCManager.h"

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

void WebServerManager::handleApiPostBambuConfig() {
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, jsonBody());
    if (err) {
        sendError(400, "Invalid JSON");
        return;
    }

    const bool enabled = doc["enabled"].is<bool>() ? doc["enabled"].as<bool>()
                                                   : (doc["enabled"] | 0) != 0;
    const char* host = doc["host"] | "";
    const char* serial = doc["serial"] | "";
    const char* accessCode = doc["access_code"] | "";

    // Checked on the JSON strings, before they are copied into fixed buffers:
    // an over-long value is refused here, never cut to fit.
    auto& config = ConfigurationManager::getInstance();
    const char* problem = BambuConfigRules::updateError(enabled, host, serial, accessCode,
                                                        config.hasBambuAccessCode());
    if (problem) {
        sendError(400, problem);
        return;
    }

    BambuConfigUpdate update;
    memset(&update, 0, sizeof(update));
    update.enabled = enabled ? 1 : 0;
    strncpy(update.host, host, sizeof(update.host) - 1);
    strncpy(update.serial, serial, sizeof(update.serial) - 1);
    strncpy(update.access_code, accessCode, sizeof(update.access_code) - 1);

    if (!config.saveBambuToNVS(update)) {
        sendError(500, "Failed to save config");
        return;
    }

    Serial.println("WebServerManager: Bambu settings saved, rebooting...");
    _server.send(200, "application/json", "{\"success\":true}");

    // Same shutdown as handleApiPostConfig: queued tag writes drain first (#107)
    for (int i = 0; i < 20 && !NFCManager::getInstance().isWriteQueueEmpty(); i++) {
        delay(100);
    }
    NFCManager::getInstance().pauseScanTask();
    delay(200);
    ESP.restart();
}

#endif  // SPOOLSENSE_BAMBU && !NATIVE_TEST
