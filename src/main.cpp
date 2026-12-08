#include <WiFi.h>
#include <DNSServer.h>
#include <time.h>
#include <ESPmDNS.h>
#include <cstring>

#include "ConfigurationManager.h"
#include "ApplicationManager.h"
#include "NFCManager.h"
#include "SpoolmanManager.h"
#include "DeductionManager.h"
#include "HomeAssistantManager.h"
#include "MemoryDiagnostics.h"
#include "DisplayI.h"
#include "LCDManager.h"
#include "TFTManager.h"
#include "LEDManager.h"
#include "WebServerManager.h"
#include "U1Manager.h"
#include "PrinterManager.h"
#include "PrusaLinkStrategy.h"
#include "InputManager.h"
#include "HardwareNFCConnectionPN532.h"
#include "HardwareNFCConnectionRC522.h"
#include "BoardPins.h"
#include "FirmwareBuildInfo.h"
#include "LogBuffer.h"
#include "OtaRollback.h"
#include <Wire.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <bootloader_common.h>

// main.cpp — ESP32 firmware entry point and hardware init. Manages WiFi, AP mode, NTP, display/LED/
// keypad peripherals, NFC reader selection, and the main loop that dispatches to task managers

// Serializes every outbound HTTP path (Spoolman, printer poll, U1, web proxy
// handlers, diagnostics) except the OTA download itself: OTA holds this from
// start through the TLS handshake as a drain barrier, then streams under
// WebServerManager::otaExclusive() alone — periodic tickers stand down and
// proxy handlers 503 instantly while it runs.
SemaphoreHandle_t g_httpMutex = nullptr;

// AP mode state
bool g_apModeActive = false;
// WiFi.softAP() result, consumed only by the OTA health check: a failed AP
// start must not count as the setup UI being reachable.
static bool g_apStartedOk = false;
static DNSServer dnsServer;
char g_apSSID[24] = {0};

// PrusaLink strategy (file-scope so it outlives setup)
static PrusaLinkStrategy prusaLinkStrategy;

// WiFi reconnection watchdog state
static bool g_wifiWasConnected = false;
static unsigned long g_lastWifiCheckMs = 0;
static unsigned long g_wifiReconnectDelay = 5000;
static unsigned long g_lastReconnectAttemptMs = 0;
static constexpr unsigned long WIFI_CHECK_INTERVAL_MS = 5000;
static constexpr unsigned long WIFI_RECONNECT_INITIAL_MS = 5000;
static constexpr unsigned long WIFI_RECONNECT_MAX_MS = 60000;
static constexpr uint16_t HTTP_PORT = 80;

// Always declared; only initialized if isLcdEnabled() at runtime
LCDManager lcdManager(0x27, 16, 2);

// TFT display — constructed in setup() after NVS config loads (needs driver type)
TFTManager* tftManagerPtr = nullptr;

// Always declared; only initialized if isLedEnabled() at runtime
LEDManager ledManager;

void startAPMode() {
  // Fallback when WiFi SSID not configured or connection fails — zero-CLI setup via captive portal
  uint8_t mac[6];
  WiFi.macAddress(mac);
  snprintf(g_apSSID, sizeof(g_apSSID), "SpoolSense-%02X%02X", mac[4], mac[5]);

  Serial.printf("Starting AP mode: %s\n", g_apSSID);

  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(IPAddress(192,168,4,1), IPAddress(192,168,4,1), IPAddress(255,255,255,0));
  g_apStartedOk = WiFi.softAP(g_apSSID);

  // Captive portal: intercept DNS queries and redirect to config page
  dnsServer.start(53, "*", IPAddress(192,168,4,1));

  g_apModeActive = true;

  Serial.printf("AP %s: %s @ 192.168.4.1\n", g_apStartedOk ? "started" : "START FAILED",
                g_apSSID);

  auto& config = ConfigurationManager::getInstance();
  if (config.isTftEnabled() && tftManagerPtr) {
    tftManagerPtr->showError(g_apSSID);
  } else if (config.isLcdEnabled()) {
    lcdManager.updateScreen(g_apSSID, "Go to 192.168.4.1");
  }
  if (config.isLedEnabled()) {
    ledManager.showWifiFailed();  // yellow/warning state
  }
}

void initWiFi() {
  auto& config = ConfigurationManager::getInstance();

  if (strlen(config.getWiFiSSID()) == 0) {
    Serial.println("WiFi SSID not configured - starting AP mode");
    startAPMode();
    return;
  }

  Serial.print("Connecting to WiFi: ");
  Serial.println(config.getWiFiSSID());

  if (config.isTftEnabled() && tftManagerPtr && !config.isBambuDashboardEnabled()) {
    tftManagerPtr->showWifiConnecting();
  } else if (config.isLcdEnabled()) {
    lcdManager.updateScreen("Connecting WiFi", "");
  }

  // Explicit STA init order matters on C3: disconnect(true) clears stale
  // association state (BSSID/PMK from prior sessions), and modem-sleep must be
  // configured before begin() or the initial 802.11 handshake runs with the
  // default sleep mode. C3 SuperMini (Plus) boards fail to associate without this.
  WiFi.disconnect(true);
  delay(100);
  WiFi.mode(WIFI_STA);
  // Keep-awake disables WIFI_PS_MIN_MODEM (Arduino default). Users on weak
  // networks report ~10 dB better RSSI with modem sleep off; costs idle current.
  WiFi.setSleep(!config.isWifiKeepAwakeEnabled());
  WiFi.setHostname(config.getHostname());
  WiFi.begin(config.getWiFiSSID(), config.getWiFiPassword());

  // Status code every 3s so failures are diagnosable from serial:
  // 1=NO_SSID_AVAIL (SSID not seen), 4=CONNECT_FAILED (auth), 6=DISCONNECTED
  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 60) {
    delay(500);
    if (attempts % 6 == 5) {
      Serial.printf(" [status=%d]", (int)WiFi.status());
    } else {
      Serial.print(".");
    }
    attempts++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("");
    Serial.print("WiFi connected! IP: ");
    Serial.println(WiFi.localIP());

    if (config.isTftEnabled() && tftManagerPtr && !config.isBambuDashboardEnabled()) {
      tftManagerPtr->showWifiConnected(WiFi.localIP().toString().c_str());
    } else if (config.isLcdEnabled()) {
      lcdManager.updateScreen("WiFi OK", WiFi.localIP().toString().c_str());
    }

    if (config.isLedEnabled()) {
      ledManager.showWifiConnected();
    }

    Serial.println("Setting up NTP...");
    configTime(0, 0, "pool.ntp.org");
    struct tm timeinfo;
    if (!getLocalTime(&timeinfo)) {
      Serial.println("Failed to obtain time");
      if (config.isTftEnabled() && tftManagerPtr) {
        tftManagerPtr->showError("NTP FAILED");
      } else if (config.isLcdEnabled()) {
        lcdManager.updateScreen("NTP FAILED", "");
      }
    } else {
      Serial.println("Time obtained");
    }

    delay(2000);  // Display settle time before task managers start
    g_wifiWasConnected = true;
  } else {
    Serial.println("");
    Serial.printf("WiFi connection failed (status=%d) - starting AP mode\n",
                  (int)WiFi.status());
    startAPMode();
  }
}

void retryNTP() {
  static bool ntpObtained = false;
  static unsigned long lastAttempt = 0;

  if (ntpObtained || g_apModeActive) return;
  // Threshold check: ~Nov 2023 onward means time was synced (cheap way to detect valid UNIX time)
  if (time(nullptr) > 1700000000) { ntpObtained = true; return; }
  // 30s throttle: NTP is slow, don't hammer it
  if (millis() - lastAttempt < 30000) return;

  lastAttempt = millis();
  Serial.println("NTP: Retrying...");
  configTime(0, 0, "pool.ntp.org");
}

void checkWiFi() {
  // Skip in AP mode — no WiFi to reconnect
  if (g_apModeActive) return;

  unsigned long now = millis();
  // Throttle checks to 5s interval to avoid thrashing WiFi state machine
  if (now - g_lastWifiCheckMs < WIFI_CHECK_INTERVAL_MS) return;
  g_lastWifiCheckMs = now;

  bool connected = (WiFi.status() == WL_CONNECTED);

  if (g_wifiWasConnected && !connected) {
    // Transition from connected → disconnected
    Serial.println("WiFi: Connection lost — starting reconnection");
    auto& config = ConfigurationManager::getInstance();
    if (config.isTftEnabled() && tftManagerPtr) {
      tftManagerPtr->showText("WiFi Lost", "Reconnecting...");
    } else if (config.isLcdEnabled()) {
      lcdManager.updateScreen("WiFi Lost", "Reconnecting...");
    }
    g_wifiReconnectDelay = WIFI_RECONNECT_INITIAL_MS;
    g_lastReconnectAttemptMs = now;
    WiFi.reconnect();
    g_wifiWasConnected = false;
  } else if (!connected && !g_wifiWasConnected) {
    // Disconnected → still disconnected: exponential backoff retry
    if (now - g_lastReconnectAttemptMs >= g_wifiReconnectDelay) {
      Serial.printf("WiFi: Reconnect attempt (backoff %lums)\n", g_wifiReconnectDelay);
      WiFi.reconnect();
      g_lastReconnectAttemptMs = now;
      // Double backoff capped at 60s to avoid hammering WiFi radio
      if (g_wifiReconnectDelay < WIFI_RECONNECT_MAX_MS) {
        g_wifiReconnectDelay *= 2;
        if (g_wifiReconnectDelay > WIFI_RECONNECT_MAX_MS) {
          g_wifiReconnectDelay = WIFI_RECONNECT_MAX_MS;
        }
      }
    }
  } else if (!g_wifiWasConnected && connected) {
    // Reconnected: re-advertise mDNS (IP may have changed if DHCP renewal)
    Serial.printf("WiFi: Reconnected! IP: %s\n", WiFi.localIP().toString().c_str());
    auto& config = ConfigurationManager::getInstance();
    if (config.isTftEnabled() && tftManagerPtr) {
      tftManagerPtr->showText("WiFi OK", WiFi.localIP().toString().c_str());
    } else if (config.isLcdEnabled()) {
      lcdManager.updateScreen("WiFi OK", WiFi.localIP().toString().c_str());
    }

    // Re-initialize mDNS after reconnection — stale entries cause lookup failures
    MDNS.end();
    const char* hostname = ConfigurationManager::getInstance().getHostname();
    if (MDNS.begin(hostname)) {
      MDNS.addService("http", "tcp", HTTP_PORT);
      Serial.printf("WiFi: mDNS restarted (%s.local)\n", hostname);
    } else {
      Serial.println("WiFi: mDNS restart failed — reachable by IP only");
    }

    g_wifiReconnectDelay = WIFI_RECONNECT_INITIAL_MS;
    g_wifiWasConnected = true;
  }
}

// Arduino confirms a freshly updated image before setup() unless this returns
// true, so a build that crashed later would never roll back. C linkage is
// required: the weak default lives in esp32-hal-misc.c.
extern "C" bool verifyRollbackLater() { return true; }

static_assert(OTA_STATE_PENDING_VERIFY == static_cast<uint32_t>(ESP_OTA_IMG_PENDING_VERIFY) &&
              OTA_STATE_INVALID == static_cast<uint32_t>(ESP_OTA_IMG_INVALID) &&
              OTA_STATE_ABORTED == static_cast<uint32_t>(ESP_OTA_IMG_ABORTED),
              "OtaRollback.h state values must match esp_ota_img_states_t");

static OtaBootRecord readOtaBootRecord(const esp_partition_t* otadata, size_t offset) {
  OtaBootRecord record = {false, 0, 0};
  esp_ota_select_entry_t entry;
  if (esp_partition_read(otadata, offset, &entry, sizeof(entry)) != ESP_OK) {
    return record;
  }
  record.valid = entry.ota_seq != UINT32_MAX &&
                 entry.crc == bootloader_common_ota_select_crc(&entry);
  record.seq = entry.ota_seq;
  record.state = entry.ota_state;
  return record;
}

// Reports a rollback and confirms a new image only after a healthy boot.
// Rules are in OtaRollback.h.
static void checkOtaBoot(bool healthy) {
  const esp_partition_t* running = esp_ota_get_running_partition();
  const char* slot = running ? running->label : "unknown";

  const esp_partition_t* otadata = esp_partition_find_first(
      ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr);
  if (otadata != nullptr &&
      otaLastUpdateRolledBack(readOtaBootRecord(otadata, 0),
                              readOtaBootRecord(otadata, otadata->erase_size))) {
    LogBuffer::getInstance().logPrintf(
        "OTA: the last update did not complete a healthy boot and was rolled back; running %s\n",
        slot);
  }

  esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
  const bool stateKnown = running != nullptr &&
                          esp_ota_get_state_partition(running, &state) == ESP_OK;
  switch (otaVerifyAction(stateKnown, static_cast<uint32_t>(state), healthy)) {
    case OtaVerifyAction::Confirm: {
      const esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
      if (err == ESP_OK) {
        LogBuffer::getInstance().logPrintf(
            "OTA: new firmware in %s confirmed after a healthy boot\n", slot);
      } else {
        LogBuffer::getInstance().logPrintf(
            "OTA: could not confirm new firmware in %s (error 0x%x); the next reboot rolls back\n",
            slot, static_cast<unsigned>(err));
      }
      break;
    }
    case OtaVerifyAction::Withhold:
      LogBuffer::getInstance().logPrintf(
          "OTA: new firmware in %s not confirmed (NFC scan task or web server not running); "
          "the next reboot rolls back\n", slot);
      break;
    case OtaVerifyAction::None:
      break;
  }
}

void setup() {
  delay(1000);
#if ARDUINO_USB_CDC_ON_BOOT
  // Native USB serial: with the port plugged in but unread, every write waits
  // out the TX timeout, which stalled boot ~45 s. Never block; the larger
  // buffer (default 256) keeps bursts intact while a monitor is reading.
  Serial.setTxBufferSize(4096);
#endif
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial.setTxTimeoutMs(0);
#endif
  delay(1000);
  Serial.println("=== Starting setup ===");
  {
    char line[96];
    formatFirmwareLine(line, sizeof(line), FIRMWARE_VERSION, firmwareBuildCommit(),
                       firmwareBoardName());
    // /logs prepends this line itself; keep it on serial only.
    Serial.println(line);
  }

  // ConfigurationManager MUST init before any hardware — it reads NVS to gate feature initialization
  if (!ConfigurationManager::getInstance().begin()) {
    Serial.println("ConfigurationManager init failed - halting");
    while (1) { delay(1000); }
  }

  auto& config = ConfigurationManager::getInstance();

  if (config.isLedEnabled()) {
    ledManager.begin(config.getLedPin());
    ledManager.showBooting();
  }

  bool tftTaskStarted = false;  // set only after the render task is live (#264)
  bool lcdTaskStarted = false;

  if (config.isTftEnabled()) {
    // TFT display: runtime driver selection from NVS
    TFTDriver tftDriver = TFTDriver::ST7789;
    if (strcmp(config.getTftDriver(), "gc9a01") == 0) {
        tftDriver = TFTDriver::GC9A01;
    } else if (strcmp(config.getTftDriver(), "ili9341") == 0) {
        tftDriver = TFTDriver::ILI9341;
    } else if (strcmp(config.getTftDriver(), "ili9488") == 0) {
        tftDriver = TFTDriver::ILI9488;
    } else if (strcmp(config.getTftDriver(), "st7796") == 0) {
        tftDriver = TFTDriver::ST7796;
    }
    tftManagerPtr = new TFTManager(tftDriver);
    tftManagerPtr->begin();
    // Boot screen and "initialized" only after the render task is live (#264)
    tftTaskStarted = tftManagerPtr->startTask();
    if (tftTaskStarted) {
      tftManagerPtr->showBoot(FIRMWARE_VERSION);
      Serial.println("TFT initialized");
    } else {
      Serial.println("Setup: TFT render task failed to start - display unavailable this boot");
    }
  } else if (config.isLcdEnabled()) {
    // I2C LCD: custom pins to avoid conflicts with NFC/TFT SPI buses
    Wire.begin(PIN_LCD_SDA, PIN_LCD_SCL);
    Serial.println("I2C initialized");

    lcdManager.begin();
    lcdTaskStarted = lcdManager.startTask();
    if (lcdTaskStarted) {
      lcdManager.updateScreen("Initializing...", "");
      Serial.println("LCD initialized");
    } else {
      Serial.println("Setup: LCD render task failed to start - display unavailable this boot");
    }

    lcdManager.setScreenTimeoutMs(config.getLcdTimeoutMs());
  }

  if (config.isKeypadEnabled()) {
    InputManager::getInstance().begin();
  }

  // ApplicationManager: message queue dispatcher with optional display backing.
  // A display whose render task failed to start is not exposed as active —
  // a dead queue would swallow every screen update (issue #264).
  DisplayI* activeDisplay = nullptr;
  if (tftTaskStarted) {
    activeDisplay = tftManagerPtr;
  } else if (lcdTaskStarted) {
    activeDisplay = &lcdManager;
  }
  if (!ApplicationManager::getInstance().begin(activeDisplay)) {
    Serial.println("ApplicationManager init failed - halting");
    while (1) { delay(1000); }
  }

  // Connect to WiFi
  initWiFi();

  // Deduction tracker mutex + claim table must exist before NFC/HA tasks
  // start (issue #329). Failure disables deduction apply (fail closed) —
  // pending amounts stay durable in NVS.
  if (!DeductionManager::getInstance().begin()) {
    Serial.println("DeductionManager init failed (static mutex) - deductions disabled");
  }

  // Global mutex: guards all HTTP clients (SpoolmanManager, ApplicationManager ASSIGN_SPOOL, PrinterManager)
  g_httpMutex = xSemaphoreCreateMutex();
  if (g_httpMutex == nullptr) {
    Serial.println("Failed to create HTTP mutex - halting");
    while (1) { delay(1000); }
  }

  // Skip network-dependent managers in AP mode (config-only)
  bool spoolmanReady = false;
  if (!g_apModeActive) {
    // Initialize SpoolmanManager
    spoolmanReady = SpoolmanManager::getInstance().begin(g_httpMutex);
    if (!spoolmanReady) {
      Serial.println("SpoolmanManager init failed - continuing without Spoolman");
    }

    // Initialize HomeAssistantManager
    if (!HomeAssistantManager::getInstance().begin()) {
      Serial.println("HomeAssistantManager init failed - continuing without HA");
    }

    // Load automation mode from config: SELF_DIRECTED (auto tag updates) vs CONTROLLED_BY_HA (manual)
    {
      uint8_t mode = config.getAutomationMode();
      ApplicationManager::getInstance().setAutomationMode(static_cast<AutomationMode>(mode));
      Serial.printf("Automation mode: %s\n",
                    mode == 0 ? "SELF_DIRECTED" : "CONTROLLED_BY_HA");
    }
  } else {
    Serial.println("AP mode active - skipping Spoolman, HA, automation init");
  }

  // NFC reader selection: PN532/RC522 (ISO14443A only) vs PN5180 (multi-format default)
  const char* nfcReader = config.getNfcReader();
  if (strcmp(nfcReader, "pn532") == 0) {
    Serial.println("NFC reader: PN532 (ISO14443A only)");
    NFCManager::getInstance().setConnection(new HardwareNFCConnectionPN532());
  } else if (strcmp(nfcReader, "rc522") == 0) {
    Serial.println("NFC reader: RC522 (ISO14443A only, no OpenPrintTag)");
    NFCManager::getInstance().setConnection(new HardwareNFCConnectionRC522());
  } else {
    Serial.printf("NFC reader: %s (default)\n", nfcReader);
  }

  // Initialize NFCManager — a failed begin OR a failed scan-task start must
  // show the same NFC FAILED indication (issue #264): either way the scanner
  // will never read a tag.
  bool nfcReady = NFCManager::getInstance().begin();
  if (nfcReady) {
    nfcReady = NFCManager::getInstance().startScanTask();
  }
  if (!nfcReady) {
    Serial.println("NFCManager init failed - continuing without NFC");
    // Same indication for begin() or scan-task failure, on a started display only
    if (tftTaskStarted && tftManagerPtr) {
      tftManagerPtr->showError("NFC FAILED");
    } else if (lcdTaskStarted) {
      lcdManager.updateScreen("NFC FAILED", "");
    }
  }

  if (!g_apModeActive) {
    // Start network task managers; every result is consumed (issue #264).
    // Failures are logged and never block boot.
    bool spoolmanStarted = spoolmanReady && SpoolmanManager::getInstance().startTask();
    if (!spoolmanStarted) {
      Serial.println("Setup: Spoolman sync task not running - Spoolman disabled this boot");
    }

    Serial.printf("Setup: HA config before startTask: enabled=%s host='%s' host_len=%u port=%u user_set=%s\n",
                  config.getHAEnabled() ? "true" : "false",
                  config.getHAMqttHost(),
                  static_cast<unsigned>(strlen(config.getHAMqttHost())),
                  static_cast<unsigned>(config.getHAMqttPort()),
                  strlen(config.getHAMqttUser()) > 0 ? "true" : "false");
    bool haConfigured = HomeAssistantManager::getInstance().isConfigured();
    bool haStarted = HomeAssistantManager::getInstance().startTask();
    if (haConfigured && !haStarted) {
      Serial.println("Setup: Home Assistant MQTT task not running this boot");
    }

    // PrusaLink printer polling: detects print start/end for spool deduction
    if (config.isPrusaLinkEnabled()) {
      PrinterManager::getInstance().begin();
      prusaLinkStrategy.setHttpMutex(g_httpMutex);
      PrinterManager::getInstance().setStrategy(&prusaLinkStrategy);
      PrinterManager::getInstance().startPollingTask();
      Serial.println("PrusaLink integration enabled");
    } else {
      Serial.println("PrusaLink integration disabled (not configured)");
    }
  }

  // A failed NFC start keeps its NFC FAILED screen instead of looking ready
  if (!nfcReady) {
    Serial.println("Setup: NFC not running — keeping the NFC FAILED screen");
  } else if (tftTaskStarted) {
    if (tftManagerPtr && !config.isBambuDashboardEnabled()) {
      tftManagerPtr->showReady();
    } else if (tftManagerPtr && config.isBambuDashboardEnabled()) {
      // Show cached dashboard or AMS Ready after full boot (TFT task is running)
      const TrayDashboardState& cached = ApplicationManager::getInstance().getTrayDashboardState();
      if (cached.has_data) {
        tftManagerPtr->showTrayDashboard(cached);
      } else {
        tftManagerPtr->showText("SpoolSense", "AMS Ready");
      }
    }
  } else if (lcdTaskStarted) {
    ApplicationManager::getInstance().showStatusScreen();
  }

  if (config.isLedEnabled()) {
    ledManager.showReady();
    // Async LED task — non-blocking calls from here. Failure is logged only;
    // the LED manager still has its synchronous fallbacks (issue #264).
    if (!ledManager.startTask()) {
      Serial.println("Setup: LED task not running this boot (sync LED fallbacks only)");
    }
  }

  // HTTP server: available in both STA and AP modes (tag reader/writer web UI)
  const bool wifiConnected = (WiFi.status() == WL_CONNECTED);
  bool webServerStarted = false;
  if (wifiConnected || g_apModeActive) {
    webServerStarted = WebServerManager::getInstance().begin(g_apModeActive);
    WebServerManager::getInstance().setDisplay(activeDisplay);
  }

  // Last step on purpose: every start-up stage has been attempted, and loop()
  // has not served a request yet, so no web-triggered reboot can come first.
  checkOtaBoot(otaBootHealthy(nfcReady, webServerStarted, wifiConnected, g_apStartedOk));

  Serial.println("=== Setup complete ===");
}

void loop() {
  // AP mode: respond to DNS queries (all redirected to config page)
  if (g_apModeActive) {
    dnsServer.processNextRequest();
  }

  // Dispatch all queued application events (tag detections, print start/end, etc.)
  ApplicationManager::getInstance().processMessages();

  // HTTP server: handle web UI requests (reader/writer pages, config, OTA)
  WebServerManager::getInstance().handleClient();

  // U1 stage mode: motion-sensor auto-pick poller (no-op unless staged)
  U1Manager::getInstance().loopTick();

  // Keypad polling: 4x3 matrix for ASSIGN_SPOOL tool number entry
  if (ConfigurationManager::getInstance().isKeypadEnabled()) {
    InputManager::getInstance().poll();
  }

  // Watchdog: detect WiFi drops and reconnect with exponential backoff
  checkWiFi();

  // Fallback: retry NTP sync if boot-time attempt failed (non-blocking 30s interval)
  retryNTP();

  // Heap + per-task stack high-water-mark baseline (60s interval, phase 1 memory work)
  MemoryDiagnostics::reportSelf(MemoryDiagnostics::Task::Loop);
  static unsigned long lastMemLog = 0;
  if (millis() - lastMemLog >= 60000) {
    lastMemLog = millis();
    MemoryDiagnostics::logStats();
  }

  // NFC scanning and other async work delegated to FreeRTOS tasks — 10ms soft delay prevents loop busywaiting
  delay(10);
}
