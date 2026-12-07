#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

// Decisions for the URL OTA download loop in WebServerManager::runOtaDownload,
// kept free of Arduino types so the native tests can drive them (#366).

// Silence longer than this fails the download. Same value as the
// http.setTimeout() used for the request.
static constexpr uint32_t OTA_STALL_TIMEOUT_MS = 30000;

enum class OtaDownloadFault : uint8_t { NONE, WRITE_FAILED, STALLED, INCOMPLETE };

// Update.write() returns how many bytes it took; anything but the full chunk
// means the flash write failed or the slot is full.
inline bool otaWriteAccepted(size_t accepted, size_t requested) {
    return accepted == requested;
}

// contentLength <= 0 means the server declared no length, so there is nothing
// to compare against and the image check in Update.end() is the only guard.
inline bool otaDownloadIsComplete(size_t written, int contentLength) {
    return contentLength <= 0 || written == (size_t)contentLength;
}

// Unsigned subtraction keeps the result correct across the millis() rollover.
inline bool otaDownloadStalled(uint32_t lastDataMs, uint32_t nowMs,
                               uint32_t timeoutMs = OTA_STALL_TIMEOUT_MS) {
    return (uint32_t)(nowMs - lastDataMs) >= timeoutMs;
}

// Text shown on the display and returned by /api/ota-status. `written` is the
// byte offset the failed chunk started at.
inline void otaDownloadFaultText(OtaDownloadFault fault, size_t written, char* out, size_t outSize) {
    switch (fault) {
        case OtaDownloadFault::WRITE_FAILED:
            snprintf(out, outSize, "Write failed at offset %u", (unsigned)written);
            break;
        case OtaDownloadFault::STALLED:
            snprintf(out, outSize, "Download stalled");
            break;
        case OtaDownloadFault::INCOMPLETE:
            snprintf(out, outSize, "Download incomplete");
            break;
        case OtaDownloadFault::NONE:
            if (outSize > 0) out[0] = '\0';
            break;
    }
}
