#ifndef BAMBU_LINK_H
#define BAMBU_LINK_H

#ifdef SPOOLSENSE_BAMBU

#include <Arduino.h>
#include <PubSubClient.h>
#include <atomic>
#include <WiFiClientSecure.h>

// BambuLink — read-only connection to a Bambu printer's own MQTT broker on the
// LAN (issue #387): port 8883 over TLS, user "bblp", the LAN access code as
// password, subscribed to device/<serial>/report.
//
// Nothing is published except one status request after each connect. Reading
// needs neither LAN Only mode nor Developer Mode.
//
// A P3C sends its whole status about once a second, around 17 KB a message, so
// the MQTT buffer is 32 KB. That is why this is a PSRAM-only build.
//
// Each message is handed to the handler on the link's own task. The handler
// must not block for long: the broker drops a client that stops reading.

class BambuLink {
public:
    using MessageHandler = void (*)(const uint8_t* payload, size_t len, void* context);
    using StateHandler = void (*)(bool connected, void* context);

    struct Stats {
        bool connected;
        int mqttState;            // PubSubClient state() of the last attempt
        uint32_t connects;
        uint32_t failures;
        uint32_t messages;
        uint32_t largestMessage;
        uint32_t lastMessageMs;   // millis() of the last message, 0 if none yet
        uint32_t connectedAtMs;   // millis() of the last successful connect
    };

    static BambuLink& getInstance();

    // Copies the strings. False when one is empty or too long.
    bool begin(const char* host, const char* serial, const char* accessCode);
    void setHandler(MessageHandler handler, void* context);
    // Called on the link's task each time the connection is made or lost.
    void setStateHandler(StateHandler handler, void* context);
    bool startTask();

    Stats stats() const;
    // begin() or startTask() failed this boot: the link never connects.
    bool startFailed() const { return startFailed_; }

private:
    static constexpr uint16_t PORT = 8883;
    static constexpr size_t MQTT_BUFFER = 32768;
    static constexpr uint32_t TASK_STACK = 12288;  // the TLS handshake runs on this task
    static constexpr uint32_t BACKOFF_MIN_MS = 2000;
    static constexpr uint32_t BACKOFF_MAX_MS = 60000;
    static constexpr uint32_t REPORT_EVERY_MS = 300000;
    // A connect attempt is bounded by these, so a firmware update that waits
    // for it (WebServerManager::enterUnlockedRequest) does not give up first.
    static constexpr uint32_t TCP_CONNECT_TIMEOUT_MS = 5000;
    static constexpr uint32_t TLS_HANDSHAKE_TIMEOUT_S = 15;
    static constexpr uint16_t MQTT_SOCKET_TIMEOUT_S = 10;  // also the wait for the broker's answer

    enum class Connect : uint8_t { Connected, Failed, Refused };

    BambuLink();
    BambuLink(const BambuLink&) = delete;
    BambuLink& operator=(const BambuLink&) = delete;

    static void taskEntry(void* self);
    static void onMqttMessage(char* topic, uint8_t* payload, unsigned int len);
    void taskLoop();
    Connect connectOnce();
    // Marks the link down; true when it was up, so the caller reports the loss once.
    bool markDisconnected();
    void logStatus(const char* when);

    WiFiClientSecure tls_;
    PubSubClient mqtt_;
    TaskHandle_t task_ = nullptr;
    portMUX_TYPE statsMux_ = portMUX_INITIALIZER_UNLOCKED;

    char host_[64] = {};
    char serial_[32] = {};
    char accessCode_[16] = {};
    char reportTopic_[56] = {};
    char requestTopic_[56] = {};
    char clientId_[24] = {};

    MessageHandler handler_ = nullptr;
    void* handlerContext_ = nullptr;
    StateHandler stateHandler_ = nullptr;
    void* stateContext_ = nullptr;
    Stats stats_ = {};
    std::atomic<bool> startFailed_{false};
};

#endif // SPOOLSENSE_BAMBU
#endif // BAMBU_LINK_H
