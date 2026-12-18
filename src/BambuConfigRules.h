#ifndef BAMBU_CONFIG_RULES_H
#define BAMBU_CONFIG_RULES_H

#include <cstddef>
#include <cstring>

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

inline bool isDigit(char c) {
    return c >= '0' && c <= '9';
}

// The page shows these next to the address field, so they are written for
// someone who has never heard of DNS. BambuConfigHTML.h carries the same
// three strings; test_bambu_page_rules.py fails when they drift apart.
constexpr char HOST_ERROR_FORMAT[] =
    "Printer host must be a name or IP address, without http:// or a port (max 63 characters)";
constexpr char HOST_ERROR_NOT_AN_IP[] =
    "That is not a complete IP address. It needs four numbers from 0 to 255 with dots between them, like 192.168.1.82.";
constexpr char HOST_ERROR_LEADING_ZERO[] =
    "Write the IP address without leading zeros, like 192.168.1.82.";

// Why a printer address is refused, or nullptr when it may be saved.
//
// The address is a host name or an IPv4 address, with no scheme, port or
// path: the link opens its own connection to the printer's fixed port.
// Underscores are let through because routers hand out such names.
//
// A value that is meant as an IP address must be a whole one. "Meant as an IP
// address" is: the last dot-separated part is all digits (no host name ends
// that way), or there is nothing but digits and dots. Without this a slip
// such as 192l168.1.82 passes as a host name, is saved, and only fails much
// later as a name that cannot be found.
//
// Leading zeros (192.168.01.82) are refused: the network stack reads a part
// with a leading zero as octal while the Arduino parser reads it as decimal,
// so 192.168.010.82 would mean two different printers depending on the caller.
inline const char* hostError(const char* s) {
    const size_t n = boundedLength(s, HOST_MAX_LEN);
    if (n == 0) return HOST_ERROR_FORMAT;

    size_t labels = 1;
    size_t lastLabel = 0;
    bool emptyLabel = (s[0] == '.');
    bool onlyDigitsAndDots = true;
    for (size_t i = 0; i < n; i++) {
        const char c = s[i];
        if (c == '.') {
            labels++;
            lastLabel = i + 1;
            if (i + 1 == n || s[i + 1] == '.') emptyLabel = true;
            continue;
        }
        if (!(isAlnum(c) || c == '-' || c == '_')) return HOST_ERROR_FORMAT;
        if (!isDigit(c)) onlyDigitsAndDots = false;
    }

    bool lastLabelIsNumber = lastLabel < n;
    for (size_t i = lastLabel; i < n; i++) {
        if (!isDigit(s[i])) lastLabelIsNumber = false;
    }

    if (!lastLabelIsNumber && !onlyDigitsAndDots) {
        const bool edgeHyphen = (s[0] == '-' || s[n - 1] == '-');
        return (emptyLabel || edgeHyphen) ? HOST_ERROR_FORMAT : nullptr;
    }

    if (emptyLabel || labels != 4) return HOST_ERROR_NOT_AN_IP;
    bool leadingZero = false;
    size_t start = 0;
    for (size_t i = 0; i <= n; i++) {
        if (i < n && s[i] != '.') continue;
        const size_t len = i - start;
        if (len > 3) return HOST_ERROR_NOT_AN_IP;
        unsigned value = 0;
        for (size_t j = start; j < i; j++) {
            if (!isDigit(s[j])) return HOST_ERROR_NOT_AN_IP;
            value = value * 10 + static_cast<unsigned>(s[j] - '0');
        }
        if (value > 255) return HOST_ERROR_NOT_AN_IP;
        if (len > 1 && s[start] == '0') leadingZero = true;
        start = i + 1;
    }
    return leadingZero ? HOST_ERROR_LEADING_ZERO : nullptr;
}

inline bool hostValid(const char* s) {
    return hostError(s) == nullptr;
}

constexpr char SERIAL_ERROR[] =
    "Serial number must be letters and digits only (max 31 characters)";
constexpr char ACCESS_CODE_ERROR[] =
    "Access code must not contain spaces (max 15 characters)";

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
    if (hasHost && hostError(host)) {
        return hostError(host);
    }
    if (hasSerial && !serialValid(serial)) {
        return SERIAL_ERROR;
    }
    if (hasCode && !accessCodeValid(accessCode)) {
        return ACCESS_CODE_ERROR;
    }
    if (enabled && !(hasHost && hasSerial && (hasCode || storedCode))) {
        return "Printer host, serial number and access code are required to enable the printer link";
    }
    return nullptr;
}

// A text value with its real length, as a JSON parser hands it over. A JSON
// string can hold a NUL ("\u0000"): read as a C string, "192.0.2.10\0:8883"
// would pass every rule above as its first ten characters and be saved as
// something the request never said.
struct Text {
    const char* data;
    size_t size;
};

// The three values of an update as C strings, sized for the limits above.
struct UpdateFields {
    char host[HOST_MAX_LEN + 1];
    char serial[SERIAL_MAX_LEN + 1];
    char accessCode[ACCESS_CODE_MAX_LEN + 1];
};

// Copies text into out as a C string. False, with out left empty, when the
// value does not fit or has a NUL inside it. Reads exactly text.size bytes.
inline bool copyText(Text text, char* out, size_t cap) {
    out[0] = '\0';
    if (text.size == 0) return true;
    if (!text.data || text.size >= cap) return false;
    if (memchr(text.data, '\0', text.size) != nullptr) return false;
    memcpy(out, text.data, text.size);
    out[text.size] = '\0';
    return true;
}

// updateError() for values that arrive with a length: fills out and returns
// why the update cannot be saved, or nullptr when it can. out is only
// meaningful when nullptr comes back.
inline const char* readUpdate(bool enabled, Text host, Text serial, Text accessCode,
                              bool storedCode, UpdateFields& out) {
    if (!copyText(host, out.host, sizeof(out.host))) return HOST_ERROR_FORMAT;
    if (!copyText(serial, out.serial, sizeof(out.serial))) return SERIAL_ERROR;
    if (!copyText(accessCode, out.accessCode, sizeof(out.accessCode))) return ACCESS_CODE_ERROR;
    return updateError(enabled, out.host, out.serial, out.accessCode, storedCode);
}

}  // namespace BambuConfigRules

#endif  // BAMBU_CONFIG_RULES_H
