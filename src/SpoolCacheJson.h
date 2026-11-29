#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

// Compact picker record. Field sizes cover the Spoolman data the pickers and
// fillFromSpoolman actually read; longer strings are truncated at refresh.
struct CachedSpool {
    int32_t id;
    float remaining_g;
    float initial_g;       // filament.weight
    float density;
    float diameter;
    uint16_t extruder_temp;  // settings_extruder_temp
    uint16_t bed_temp;       // settings_bed_temp
    char vendor[24];
    char material[16];
    char name[32];
    char color_hex[10];      // RRGGBB or RRGGBBAA + NUL
};

// Appends src to out as JSON string content (no quotes), escaping ", \ and
// control chars. Returns chars written, or (size_t)-1 on overflow.
inline size_t spoolCacheEscape(const char* src, char* out, size_t outSize) {
    size_t w = 0;
    for (const char* p = src; *p; p++) {
        char c = *p;
        const char* rep = nullptr;
        char buf[8];
        if (c == '"') rep = "\\\"";
        else if (c == '\\') rep = "\\\\";
        else if ((unsigned char)c < 0x20) { snprintf(buf, sizeof(buf), "\\u%04x", c); rep = buf; }
        if (rep) {
            size_t rl = strlen(rep);
            if (w + rl >= outSize) return (size_t)-1;
            memcpy(out + w, rep, rl); w += rl;
        } else {
            if (w + 1 >= outSize) return (size_t)-1;
            out[w++] = c;
        }
    }
    if (w >= outSize) return (size_t)-1;
    out[w] = '\0';
    return w;
}

// Emits one record as a Spoolman-shaped JSON object. Returns bytes written,
// or 0 on overflow (out[0] set to NUL).
inline size_t spoolCacheEmitJson(const CachedSpool& s, char* out, size_t outSize) {
    // 6x: a control character escapes to \uXXXX — six bytes per source byte
    char vendor[6 * sizeof(s.vendor)];
    char material[6 * sizeof(s.material)];
    char name[6 * sizeof(s.name)];
    char colorHex[6 * sizeof(s.color_hex)];
    if (spoolCacheEscape(s.vendor, vendor, sizeof(vendor)) == (size_t)-1) vendor[0] = '\0';
    if (spoolCacheEscape(s.material, material, sizeof(material)) == (size_t)-1) material[0] = '\0';
    if (spoolCacheEscape(s.name, name, sizeof(name)) == (size_t)-1) name[0] = '\0';
    if (spoolCacheEscape(s.color_hex, colorHex, sizeof(colorHex)) == (size_t)-1) colorHex[0] = '\0';

    int w = snprintf(out, outSize,
        "{\"id\":%ld,\"remaining_weight\":%.4g,\"filament\":{\"name\":\"%s\","
        "\"material\":\"%s\",\"color_hex\":\"%s\",\"weight\":%.4g,\"density\":%.4g,"
        "\"diameter\":%.4g,\"settings_extruder_temp\":%u,\"settings_bed_temp\":%u,"
        "\"vendor\":{\"name\":\"%s\"}}}",
        (long)s.id, s.remaining_g, name, material, colorHex,
        s.initial_g, s.density, s.diameter,
        (unsigned)s.extruder_temp, (unsigned)s.bed_temp, vendor);
    if (w < 0 || (size_t)w >= outSize) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)w;
}

// One TCP segment; holds the worst-case record (~709 B) plus its comma.
constexpr size_t kSpoolCacheBatchBytes = 1460;

// Writes "[" rec ("," rec)* "]" through sink(const char*, size_t), packing whole
// records into chunks of at most bufSize bytes (bufSize >= 2). A record that
// does not fit an empty buffer is skipped. sink is never called with length 0.
template <typename Sink>
inline void spoolCacheEmitArray(const CachedSpool* recs, size_t count,
                                char* buf, size_t bufSize, Sink&& sink) {
    size_t len = 0;
    bool first = true;
    buf[len++] = '[';
    for (size_t i = 0; i < count;) {
        size_t sep = first ? 0 : 1;
        size_t n = (len + sep < bufSize)
            ? spoolCacheEmitJson(recs[i], buf + len + sep, bufSize - len - sep)
            : 0;
        if (n > 0) {
            if (sep) buf[len] = ',';
            len += sep + n;
            first = false;
            i++;
        } else if (len > 0) {
            sink(buf, len);
            len = 0;  // retry the same record into the empty buffer
        } else {
            i++;  // too big even for an empty buffer
        }
    }
    buf[len++] = ']';
    sink(buf, len);
}
