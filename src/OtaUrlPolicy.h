#pragma once

#include <cstddef>
#include <cstdio>
#include <cstring>

// URL OTA only downloads this project's GitHub release assets.
inline constexpr char OTA_ALLOWED_PREFIX[] = "https://github.com/SpoolSense/";

inline bool otaUrlAllowed(const char* url) {
    return url != nullptr &&
           strncmp(url, OTA_ALLOWED_PREFIX, sizeof(OTA_ALLOWED_PREFIX) - 1) == 0;
}

inline constexpr char OTA_TLS_FAIL_MSG[] = "Certificate check failed";

// True when an mbedTLS error means the server certificate was rejected
// (untrusted chain, wrong host name, malformed certificate). Running out of
// memory and plain connection errors are not certificate failures.
inline bool otaTlsErrorIsCertFailure(int tlsErr) {
    if (tlsErr >= 0 || tlsErr < -0x7FFF) return false;
    const int high = (-tlsErr) & 0x7F80;
    if (high == 0x2880) return false;                   // MBEDTLS_ERR_X509_ALLOC_FAILED
    if (high >= 0x2080 && high <= 0x3000) return true;  // MBEDTLS_ERR_X509_*
    return high == 0x7A00 || high == 0x7680;            // SSL_BAD_CERTIFICATE, SSL_CA_CHAIN_REQUIRED
}

// A negative httpCode means no HTTP status arrived, the only case where the
// TLS error describes the failure.
inline bool otaDownloadFailedCertCheck(int httpCode, int tlsErr) {
    return httpCode < 0 && otaTlsErrorIsCertFailure(tlsErr);
}

inline void otaFormatDownloadError(char* out, size_t outSize, int httpCode, int tlsErr) {
    if (otaDownloadFailedCertCheck(httpCode, tlsErr)) {
        snprintf(out, outSize, "%s", OTA_TLS_FAIL_MSG);
    } else {
        snprintf(out, outSize, "Download failed: HTTP %d", httpCode);
    }
}
