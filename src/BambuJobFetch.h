#ifndef BAMBU_JOB_FETCH_H
#define BAMBU_JOB_FETCH_H

#ifdef SPOOLSENSE_BAMBU

#include <Arduino.h>

#include "BambuCrc32.h"
#include "BambuGcodeUsage.h"
#include "BambuInflate.h"
#include "BambuRangeReader.h"

// BambuJobFetch — turns the print file a Bambu printer announces into the
// grams-per-layer table (issue #388).
//
// run() fetches the zip's directory, finds the gcode entry, then streams that
// entry off the network through the unzip into the usage counter. Nothing but
// one 256 KB network chunk, the 32 KB unzip window and the table is ever held.
// The table is only kept when the unpacked bytes match the size and CRC the
// zip records for the entry.
//
// run() blocks for the whole download, tens of seconds for a large print, so
// it belongs on its own task. All large buffers come from PSRAM.

class BambuJobFetch {
public:
    static constexpr size_t MAX_ROWS = 16384;  // 128 KB; a row per layer and filament

    BambuJobFetch() = default;
    ~BambuJobFetch();

    // Allocates the buffers once. False when PSRAM is short.
    bool begin();

    bool run(const char* url, const char* entryName);

    const BambuUsageRow* rows() const { return rows_; }
    size_t rowCount() const { return counter_ ? counter_->rowCount() : 0; }
    const BambuGcodeUsage* counter() const { return counter_; }
    const char* error() const { return error_; }
    // run() failed because a firmware update took the network: the same
    // print can be fetched again once the update is over.
    bool stoppedForOta() const { return otaStopped_; }

    uint32_t fileSize() const { return reader_.fileSize(); }
    uint32_t bytesFetched() const { return reader_.bytesFetched(); }
    uint32_t requests() const { return reader_.requests(); }
    uint32_t elapsedMs() const { return elapsedMs_; }

private:
    struct Unzip;  // the inflate work area and its window, kept in PSRAM

    static int readByte(void* self);
    static bool write(void* self, const uint8_t* data, size_t len);
    bool fetchAndCount(const char* entryName);
    void fail(const char* format, ...) __attribute__((format(printf, 2, 3)));

    BambuRangeReader reader_;
    BambuUsageRow* rows_ = nullptr;
    BambuGcodeUsage* counter_ = nullptr;
    Unzip* unzip_ = nullptr;
    BambuCrc32 crc_;
    uint32_t expectedSize_ = 0;
    uint64_t written_ = 0;
    uint32_t elapsedMs_ = 0;
    bool otaStopped_ = false;
    char error_[128] = {};
};

#endif // SPOOLSENSE_BAMBU
#endif // BAMBU_JOB_FETCH_H
