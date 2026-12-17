#ifndef FIRMWARE_BUILD_INFO_H
#define FIRMWARE_BUILD_INFO_H

#include <cstddef>
#include <cstdio>
#include <cstring>

// Short git commit baked in at build time, or "unknown".
const char* firmwareBuildCommit();

// The Bambu direct mode build exists for one board only. Its id below is tied
// to that board, so the flag on any other env would report the wrong image.
#if defined(SPOOLSENSE_BAMBU) && !defined(BOARD_S3_DEVKITC)
#error "SPOOLSENSE_BAMBU is only supported on the esp32s3devkitc_bambu env"
#endif

// PlatformIO env name; the OTA page downloads spoolsense_scanner_<board>.bin
// by this string. XIAO must precede BOARD_ESP32_C6: its env defines both.
// SPOOLSENSE_BAMBU must precede BOARD_S3_DEVKITC for the same reason: its env
// keeps the plain S3 board flags, and an update must never hand it the plain
// S3 image.
inline const char* firmwareBoardName() {
#if defined(SPOOLSENSE_BAMBU)
    return "esp32s3devkitc_bambu";
#elif defined(BOARD_SEEED_XIAO_ESP32_C6)
    return "seeed_xiao_esp32c6";
#elif defined(BOARD_ESP32_C6)
    return "esp32c6";
#elif defined(BOARD_ESP32_C5)
    return "esp32c5";
#elif defined(BOARD_ESP32_C3)
    return "esp32c3";
#elif defined(BOARD_S3_DEVKITC)
    return "esp32s3devkitc";
#elif defined(BOARD_ESP32_S3)
    return "esp32s3zero";
#else
    return "esp32dev";
#endif
}

// Writes "SpoolSense <version> (<commit>) <board>"; null or empty parts become
// "unknown". Returns snprintf's result, or 0 when out is null or size is 0.
inline int formatFirmwareLine(char* out, size_t size, const char* version,
                              const char* commit, const char* board) {
    if (!out || size == 0) return 0;
    auto part = [](const char* s) { return (s && *s) ? s : "unknown"; };
    return std::snprintf(out, size, "SpoolSense %s (%s) %s",
                         part(version), part(commit), part(board));
}

// Writes "<identity line>\n<log>" into out (size bytes, NUL-terminated).
// Returns the number of characters written, or 0 when out is null or size is
// 0. The log is truncated to fit; log may overlap out.
inline int formatLogsWithIdentity(char* out, size_t size, const char* version,
                                  const char* commit, const char* board,
                                  const char* log) {
    if (!out || size == 0) return 0;
    int n = formatFirmwareLine(out, size, version, commit, board);
    if (n < 0) return 0;
    size_t pos = (static_cast<size_t>(n) < size) ? static_cast<size_t>(n)
                                                 : size - 1;
    if (pos + 1 < size) {
        out[pos] = '\n';
        pos++;
    }
    out[pos] = '\0';
    if (log) {
        size_t room = size - pos - 1;
        size_t len = std::strlen(log);
        if (len > room) len = room;
        std::memmove(out + pos, log, len);
        pos += len;
        out[pos] = '\0';
    }
    return static_cast<int>(pos);
}

#endif // FIRMWARE_BUILD_INFO_H
