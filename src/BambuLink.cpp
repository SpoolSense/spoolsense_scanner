#ifdef SPOOLSENSE_BAMBU

#include "BambuLink.h"

#include <WiFi.h>
#include <esp_heap_caps.h>
#include <mbedtls/platform.h>

#include "LogBuffer.h"
#include "TaskUtils.h"
#include "WebServerManager.h"

BambuLink& BambuLink::getInstance() {
    static BambuLink instance;
    return instance;
}

BambuLink::BambuLink() : mqtt_(tls_) {}

namespace {

// A TLS session costs about 60 KB. Left on the internal heap, the printer link
// and a print file download together would leave too little for WiFi and the
// rest, so TLS memory is taken from PSRAM first.
void* tlsCalloc(size_t count, size_t size) {
    return heap_caps_calloc_prefer(count, size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                   MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

}  // namespace

bool BambuLink::begin(const char* host, const char* serial, const char* accessCode) {
    startFailed_ = true;  // until every step below has worked
    if (!host || !serial || !accessCode) return false;
    const size_t hostLen = strlen(host);
    const size_t serialLen = strlen(serial);
    const size_t codeLen = strlen(accessCode);
    if (hostLen == 0 || hostLen >= sizeof(host_) || serialLen == 0 || serialLen >= sizeof(serial_) ||
        codeLen == 0 || codeLen >= sizeof(accessCode_)) {
        return false;
    }
    memcpy(host_, host, hostLen + 1);
    memcpy(serial_, serial, serialLen + 1);
    memcpy(accessCode_, accessCode, codeLen + 1);
    snprintf(reportTopic_, sizeof(reportTopic_), "device/%s/report", serial_);
    snprintf(requestTopic_, sizeof(requestTopic_), "device/%s/request", serial_);

    uint8_t mac[6];
    WiFi.macAddress(mac);
    snprintf(clientId_, sizeof(clientId_), "spoolsense-%02x%02x%02x", mac[3], mac[4], mac[5]);

    mbedtls_platform_set_calloc_free(tlsCalloc, free);

    // The printer's certificate is signed by Bambu's own device CA, which
    // differs between printer generations. Pinning is tracked in #387.
    tls_.setInsecure();
    tls_.setConnectionTimeout(TCP_CONNECT_TIMEOUT_MS);
    tls_.setHandshakeTimeout(TLS_HANDSHAKE_TIMEOUT_S);

    mqtt_.setServer(host_, PORT);
    mqtt_.setKeepAlive(30);
    mqtt_.setSocketTimeout(MQTT_SOCKET_TIMEOUT_S);
    mqtt_.setCallback(onMqttMessage);
    if (!mqtt_.setBufferSize(MQTT_BUFFER)) {
        LogBuffer::getInstance().logPrintf("BambuLink: no memory for the %u byte MQTT buffer\n",
                                           static_cast<unsigned>(MQTT_BUFFER));
        return false;
    }
    startFailed_ = false;
    return true;
}

void BambuLink::setHandler(MessageHandler handler, void* context) {
    handler_ = handler;
    handlerContext_ = context;
}

void BambuLink::setStateHandler(StateHandler handler, void* context) {
    stateHandler_ = handler;
    stateContext_ = context;
}

bool BambuLink::startTask() {
    if (task_ || host_[0] == '\0') return false;
    const BaseType_t rc = createTaskWithAffinity(taskEntry, "BambuLink", TASK_STACK, this, 1, &task_, 1);
    if (!taskCreationSucceeded(rc, &task_)) {
        LogBuffer::getInstance().logPrintf("BambuLink: task start failed (rc=%ld)\n", static_cast<long>(rc));
        task_ = nullptr;
        startFailed_ = true;
        return false;
    }
    return true;
}

BambuLink::Stats BambuLink::stats() const {
    portENTER_CRITICAL(const_cast<portMUX_TYPE*>(&statsMux_));
    const Stats copy = stats_;
    portEXIT_CRITICAL(const_cast<portMUX_TYPE*>(&statsMux_));
    return copy;
}

void BambuLink::taskEntry(void* self) {
    static_cast<BambuLink*>(self)->taskLoop();
}

void BambuLink::onMqttMessage(char* /*topic*/, uint8_t* payload, unsigned int len) {
    BambuLink& link = getInstance();
    portENTER_CRITICAL(&link.statsMux_);
    link.stats_.messages++;
    if (len > link.stats_.largestMessage) link.stats_.largestMessage = len;
    link.stats_.lastMessageMs = millis();
    portEXIT_CRITICAL(&link.statsMux_);
    if (link.handler_) link.handler_(payload, len, link.handlerContext_);
}

// A firmware update waits for a connect in flight: the handshake takes the
// heap the update needs. Refused when an update has started; a connect that
// ended while one was waiting is closed again before the update goes on. The
// connected session is not counted: the task loop closes it for the update.
BambuLink::Connect BambuLink::connectOnce() {
    // The TCP connect, the TLS handshake and the MQTT connect, with leeway
    // for a host name lookup, end before a waiting update gives up.
    static_assert(TCP_CONNECT_TIMEOUT_MS + TLS_HANDSHAKE_TIMEOUT_S * 1000 + MQTT_SOCKET_TIMEOUT_S * 1000 + 5000 <=
                      WebServerManager::OTA_UNLOCKED_WAIT_MS,
                  "a printer connect must end inside the firmware update's wait");
    WebServerManager& web = WebServerManager::getInstance();
    if (!web.enterUnlockedRequest()) return Connect::Refused;
    const size_t before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const uint32_t started = millis();
    const bool ok = mqtt_.connect(clientId_, "bblp", accessCode_);
    if (ok && web.otaExclusive()) {
        mqtt_.disconnect();
        tls_.stop();
        web.leaveUnlockedRequest();
        return Connect::Refused;
    }
    char tlsError[80] = {};
    if (!ok) {
        tls_.lastError(tlsError, sizeof(tlsError));
        tls_.stop();
    }
    web.leaveUnlockedRequest();

    portENTER_CRITICAL(&statsMux_);
    stats_.connected = ok;
    stats_.mqttState = mqtt_.state();
    if (ok) {
        stats_.connects++;
        stats_.connectedAtMs = millis();
        // A status from before a reconnect says nothing about this session.
        stats_.messages = 0;
    } else {
        stats_.failures++;
    }
    portEXIT_CRITICAL(&statsMux_);

    if (!ok) {
        LogBuffer::getInstance().logPrintf("BambuLink: connect to %s failed after %lu ms (mqtt_state=%d tls='%s')\n",
                                           host_, static_cast<unsigned long>(millis() - started), mqtt_.state(),
                                           tlsError);
        return Connect::Failed;
    }

    LogBuffer::getInstance().logPrintf(
        "BambuLink: connected to %s in %lu ms, TLS took %d bytes of internal heap\n", host_,
        static_cast<unsigned long>(millis() - started),
        static_cast<int>(before) - static_cast<int>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));

    if (!mqtt_.subscribe(reportTopic_)) {
        LogBuffer::getInstance().logPrintf("BambuLink: subscribe failed\n");
        mqtt_.disconnect();
        return Connect::Failed;
    }
    // P1 and A1 printers only send changes; this asks for one full status.
    mqtt_.publish(requestTopic_, "{\"pushing\":{\"sequence_id\":\"0\",\"command\":\"pushall\"}}");
    return Connect::Connected;
}

bool BambuLink::markDisconnected() {
    portENTER_CRITICAL(&statsMux_);
    const bool wasConnected = stats_.connected;
    stats_.connected = false;
    portEXIT_CRITICAL(&statsMux_);
    return wasConnected;
}

void BambuLink::logStatus(const char* when) {
    const Stats s = stats();
    LogBuffer::getInstance().logPrintf(
        "BambuLink: %s connected=%d msgs=%lu largest=%lu connects=%lu fails=%lu | heap int free=%u min=%u "
        "psram free=%u | stack free=%u\n",
        when, s.connected, static_cast<unsigned long>(s.messages), static_cast<unsigned long>(s.largestMessage),
        static_cast<unsigned long>(s.connects), static_cast<unsigned long>(s.failures),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
        static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
        static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
}

void BambuLink::taskLoop() {
    uint32_t backoffMs = BACKOFF_MIN_MS;
    // Elapsed time since the last failed attempt, so a millis() wrap during a
    // long healthy session cannot hold off the next connect.
    bool retryPending = false;
    uint32_t failedAtMs = 0;
    uint32_t waitMs = 0;
    uint32_t lastReportMs = 0;

    for (;;) {
        // An OTA download needs the heap and the radio to itself.
        if (WebServerManager::getInstance().otaExclusive()) {
            if (mqtt_.connected()) {
                mqtt_.disconnect();
                tls_.stop();
                LogBuffer::getInstance().logPrintf("BambuLink: closed for the firmware update\n");
            }
            if (markDisconnected() && stateHandler_) stateHandler_(false, stateContext_);
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        if (!mqtt_.connected()) {
            if (markDisconnected()) {
                LogBuffer::getInstance().logPrintf("BambuLink: connection lost (mqtt_state=%d)\n", mqtt_.state());
                tls_.stop();
                if (stateHandler_) stateHandler_(false, stateContext_);
            }
            // connectOnce() checks again: a firmware update may have started
            // since the top of the loop, and a connect takes the heap and the radio.
            if (WiFi.status() == WL_CONNECTED && (!retryPending || millis() - failedAtMs >= waitMs)) {
                const Connect result = connectOnce();
                if (result == Connect::Connected) {
                    if (stateHandler_) stateHandler_(true, stateContext_);
                    retryPending = false;
                    backoffMs = BACKOFF_MIN_MS;
                    logStatus("after connect");
                } else if (result == Connect::Failed) {
                    retryPending = true;
                    failedAtMs = millis();
                    waitMs = backoffMs;
                    backoffMs = backoffMs * 2 > BACKOFF_MAX_MS ? BACKOFF_MAX_MS : backoffMs * 2;
                }
            }
            vTaskDelay(pdMS_TO_TICKS(250));
            continue;
        }

        mqtt_.loop();
        if (millis() - lastReportMs >= REPORT_EVERY_MS) {
            lastReportMs = millis();
            logStatus("status");
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

#endif // SPOOLSENSE_BAMBU
