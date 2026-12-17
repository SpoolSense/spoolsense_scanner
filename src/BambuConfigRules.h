#ifndef BAMBU_CONFIG_RULES_H
#define BAMBU_CONFIG_RULES_H

#include <cstddef>

// BambuConfigRules — what the Bambu direct mode printer settings may hold
// (issue #387). The settings API and the NVS read both go through these, so a
// value that was refused on save can never come back from flash either.
//
// A field over its limit is refused, never cut: a shortened serial or access
// code looks saved and then fails to log in with nothing to explain why.

namespace BambuConfigRules {

// Lengths without the terminating NUL.
constexpr size_t HOST_MAX_LEN = 63;
constexpr size_t SERIAL_MAX_LEN = 31;
constexpr size_t ACCESS_CODE_MAX_LEN = 15;

// Length of s if it is 1..maxLen characters, else 0. Never reads past maxLen + 1.
inline size_t boundedLength(const char* s, size_t maxLen) {
    if (!s) return 0;
    size_t n = 0;
    while (s[n] != '\0') {
        if (++n > maxLen) return 0;
    }
    return n;
}

inline bool isAlnum(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

// A host name or an IPv4 address, with no scheme, port or path: the link
// opens its own connection to the printer's fixed port. Underscores are let
// through because routers hand out such names.
inline bool hostValid(const char* s) {
    const size_t n = boundedLength(s, HOST_MAX_LEN);
    if (n == 0) return false;
    for (size_t i = 0; i < n; i++) {
        const char c = s[i];
        if (!(isAlnum(c) || c == '.' || c == '-' || c == '_')) return false;
    }
    const char first = s[0];
    const char last = s[n - 1];
    return first != '.' && first != '-' && last != '.' && last != '-';
}

// The serial becomes part of an MQTT topic, so '/', '+' and '#' must never
// get in. Bambu serials are letters and digits only.
inline bool serialValid(const char* s) {
    const size_t n = boundedLength(s, SERIAL_MAX_LEN);
    if (n == 0) return false;
    for (size_t i = 0; i < n; i++) {
        if (!isAlnum(s[i])) return false;
    }
    return true;
}

// Printable ASCII without spaces. A pasted code with a space or a line break
// at the end is refused instead of being stored as a code that cannot match.
inline bool accessCodeValid(const char* s) {
    const size_t n = boundedLength(s, ACCESS_CODE_MAX_LEN);
    if (n == 0) return false;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < 0x21 || s[i] > 0x7E) return false;
    }
    return true;
}

// Why a settings update cannot be saved, or nullptr when it can. Host and
// serial may stay empty while the link is off. An empty access code means
// "keep the stored one"; storedCode says whether there is one to keep.
inline const char* updateError(bool enabled, const char* host, const char* serial,
                               const char* accessCode, bool storedCode) {
    const bool hasHost = host && host[0] != '\0';
    const bool hasSerial = serial && serial[0] != '\0';
    const bool hasCode = accessCode && accessCode[0] != '\0';
    if (hasHost && !hostValid(host)) {
        return "Printer host must be a name or IP address, without http:// or a port (max 63 characters)";
    }
    if (hasSerial && !serialValid(serial)) {
        return "Serial number must be letters and digits only (max 31 characters)";
    }
    if (hasCode && !accessCodeValid(accessCode)) {
        return "Access code must not contain spaces (max 15 characters)";
    }
    if (enabled && !(hasHost && hasSerial && (hasCode || storedCode))) {
        return "Printer host, serial number and access code are required to enable the printer link";
    }
    return nullptr;
}

}  // namespace BambuConfigRules

#endif  // BAMBU_CONFIG_RULES_H
