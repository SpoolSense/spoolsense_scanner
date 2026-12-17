#ifdef SPOOLSENSE_BAMBU

#include "BambuJobFetch.h"

#include <cstdarg>
#include <esp_heap_caps.h>
#include <new>

#include "BambuDownloadRules.h"
#include "BambuZip.h"

struct BambuJobFetch::Unzip {
    BambuInflate inflate;
    uint8_t window[BambuInflate::WINDOW_SIZE];
};

namespace {

void* psramAlloc(size_t size) {
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

}  // namespace

BambuJobFetch::~BambuJobFetch() {
    if (unzip_) heap_caps_free(unzip_);
    if (counter_) heap_caps_free(counter_);
    if (rows_) heap_caps_free(rows_);
}

bool BambuJobFetch::begin() {
    if (rows_) return true;
    rows_ = static_cast<BambuUsageRow*>(psramAlloc(sizeof(BambuUsageRow) * MAX_ROWS));
    void* counterMem = psramAlloc(sizeof(BambuGcodeUsage));
    void* unzipMem = psramAlloc(sizeof(Unzip));
    if (!rows_ || !counterMem || !unzipMem) {
        if (rows_) heap_caps_free(rows_);
        if (counterMem) heap_caps_free(counterMem);
        if (unzipMem) heap_caps_free(unzipMem);
        rows_ = nullptr;
        fail("no PSRAM for the usage table and unzip buffers");
        return false;
    }
    counter_ = new (counterMem) BambuGcodeUsage(rows_, MAX_ROWS);
    unzip_ = new (unzipMem) Unzip();
    return true;
}

bool BambuJobFetch::run(const char* url, const char* entryName) {
    const uint32_t started = millis();
    error_[0] = '\0';
    otaStopped_ = false;
    if (!begin()) return false;
    counter_->reset();
    crc_.reset();
    written_ = 0;

    bool ok = false;
    if (!BambuDownloadRules::fileUrlUsable(url)) {
        // The server's certificate is not checked yet, so a link from a
        // forged report must at least not point at an address directly.
        fail("the print file link is not an https address on a named host");
    } else if (!reader_.open(url)) {
        fail("%s", reader_.lastError());
    } else {
        ok = fetchAndCount(entryName);
        otaStopped_ = !ok && reader_.stoppedForOta();
    }
    reader_.close();
    elapsedMs_ = millis() - started;
    return ok;
}

bool BambuJobFetch::fetchAndCount(const char* entryName) {
    const uint8_t* tail = nullptr;
    size_t tailLen = 0;
    if (!reader_.fetchTail(BambuZip::MAX_TAIL_SIZE, &tail, &tailLen)) {
        fail("directory: %s", reader_.lastError());
        return false;
    }
    const uint32_t fileSize = reader_.fileSize();
    BambuZipDirectory dir;
    if (BambuZip::findDirectory(tail, tailLen, fileSize, &dir) != BambuZip::Result::Ok) {
        fail("not a zip the scanner can read (%lu bytes)", static_cast<unsigned long>(fileSize));
        return false;
    }
    // The directory sits right before the end record, so it is inside the
    // tail for any normal file. One that is not would need its own request.
    const uint32_t tailStart = fileSize - static_cast<uint32_t>(tailLen);
    if (dir.offset < tailStart || dir.offset - tailStart + dir.size > tailLen) {
        fail("zip directory of %lu bytes is too large", static_cast<unsigned long>(dir.size));
        return false;
    }
    BambuZipEntry entry;
    const BambuZip::Result found =
        BambuZip::findEntry(tail + (dir.offset - tailStart), dir.size, dir, entryName, &entry);
    if (found != BambuZip::Result::Ok) {
        fail("%s in the print file: %s", entryName,
             found == BambuZip::Result::NotFound ? "not found" : "cannot be read");
        return false;
    }
    if (entry.method != BambuZip::METHOD_DEFLATE) {
        fail("%s is stored in a way the scanner does not unpack", entryName);
        return false;
    }

    uint8_t header[BambuZip::LOCAL_HEADER_SIZE];
    uint32_t dataOffset = 0;
    reader_.seek(entry.localHeaderOffset, sizeof(header));
    if (reader_.readBytes(header, sizeof(header)) != sizeof(header) ||
        BambuZip::localDataOffset(header, sizeof(header), &dataOffset) != BambuZip::Result::Ok) {
        fail("entry header: %s", reader_.lastError()[0] ? reader_.lastError() : "damaged");
        return false;
    }
    const uint64_t dataStart = static_cast<uint64_t>(entry.localHeaderOffset) + dataOffset;
    if (dataStart + entry.compressedSize > dir.offset) {
        fail("entry runs into the zip directory");
        return false;
    }

    expectedSize_ = entry.uncompressedSize;
    reader_.seek(static_cast<uint32_t>(dataStart), entry.compressedSize);
    const BambuInflate::Result result = unzip_->inflate.run(unzip_->window, readByte, this, write, this);
    if (result != BambuInflate::Result::Ok) {
        fail("unpack stopped (%d) after %llu bytes: %s", static_cast<int>(result),
             static_cast<unsigned long long>(written_), reader_.lastError());
        return false;
    }
    if (written_ != entry.uncompressedSize || unzip_->inflate.bytesIn() != entry.compressedSize ||
        crc_.value() != entry.crc32) {
        fail("unpacked gcode does not match the zip's size or CRC");
        return false;
    }
    // An empty entry passes every check above and gives a table with no rows,
    // which would settle the print as having used nothing.
    if (written_ == 0) {
        fail("the print file's gcode is empty");
        return false;
    }
    if (!counter_->finish()) {
        fail("gcode not usable (overflow=%d header=%d absolute=%d damaged=%d)", counter_->overflowed(),
             counter_->headerMissing(), counter_->absoluteExtrusion(), counter_->damaged());
        return false;
    }
    return true;
}

int BambuJobFetch::readByte(void* self) {
    return static_cast<BambuJobFetch*>(self)->reader_.readByte();
}

bool BambuJobFetch::write(void* self, const uint8_t* data, size_t len) {
    BambuJobFetch* fetch = static_cast<BambuJobFetch*>(self);
    // A damaged stream can unpack without end; the zip says how much is right.
    if (fetch->written_ + len > fetch->expectedSize_) return false;
    fetch->written_ += len;
    fetch->crc_.update(data, len);
    fetch->counter_->feed(reinterpret_cast<const char*>(data), len);
    return true;
}

void BambuJobFetch::fail(const char* format, ...) {
    va_list args;
    va_start(args, format);
    vsnprintf(error_, sizeof(error_), format, args);
    va_end(args);
}

#endif // SPOOLSENSE_BAMBU
