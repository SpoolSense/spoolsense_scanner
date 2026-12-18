#ifdef SPOOLSENSE_BAMBU

#include "BambuRangeReader.h"

#include <cstdarg>
#include <esp_heap_caps.h>

#include "BambuDownloadRules.h"
#include "WebServerManager.h"

namespace {

// A firmware update waits for the request to let go of its connection.
struct UpdateHold {
    bool entered = WebServerManager::getInstance().enterUnlockedRequest();
    ~UpdateHold() {
        if (entered) WebServerManager::getInstance().leaveUnlockedRequest();
    }
};

}  // namespace

bool BambuRangeReader::open(const char* url) {
    close();
    otaStopped_ = false;
    if (!url || strlen(url) >= URL_MAX) {
        fail("link missing or longer than %u characters", static_cast<unsigned>(URL_MAX - 1));
        return false;
    }
    strcpy(url_, url);
    for (Lane& lane : lanes_) {
        if (!startLane(lane)) {
            close();
            fail("no memory for %u downloads of %u bytes", static_cast<unsigned>(LANES),
                 static_cast<unsigned>(CHUNK_SIZE));
            return false;
        }
    }
    open_ = true;
    failed_ = false;
    error_[0] = '\0';
    fileSize_ = bytesFetched_ = requests_ = 0;
    seek(0, 0);
    return true;
}

bool BambuRangeReader::startLane(Lane& lane) {
    lane.owner = this;
    lane.busy = lane.quit = false;
    lane.buffer = static_cast<uint8_t*>(heap_caps_malloc(CHUNK_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    lane.stack = static_cast<StackType_t*>(heap_caps_malloc(LANE_STACK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    lane.tcb = static_cast<StaticTask_t*>(heap_caps_malloc(sizeof(StaticTask_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    lane.go = xSemaphoreCreateBinary();
    lane.ready = xSemaphoreCreateBinary();
    lane.gone = xSemaphoreCreateBinary();
    if (!lane.buffer || !lane.stack || !lane.tcb || !lane.go || !lane.ready || !lane.gone) return false;

    // The link is a time-limited signed address on a storage host that is
    // not known in advance. What is read is checked against the zip's CRC.
    lane.tls.setInsecure();
    lane.tls.setHandshakeTimeout(HANDSHAKE_TIMEOUT_S);
    lane.http.setReuse(true);
    lane.http.setConnectTimeout(10000);
    lane.http.setTimeout(READ_TIMEOUT_MS);
    lane.task = xTaskCreateStaticPinnedToCore(laneEntry, "BambuLane", LANE_STACK, &lane, 1, lane.stack, lane.tcb,
                                              LANE_CORE);
    return lane.task != nullptr;
}

void BambuRangeReader::stopLane(Lane& lane) {
    if (lane.task) {
        lane.quit = true;
        xSemaphoreGive(lane.go);
        xSemaphoreTake(lane.gone, portMAX_DELAY);
        // The stack and the task record are freed below, so the task must be
        // parked, not merely about to park, before it is deleted.
        while (eTaskGetState(lane.task) != eSuspended) vTaskDelay(1);
        vTaskDelete(lane.task);
        lane.task = nullptr;
    }
    lane.http.end();
    lane.tls.stop();
    if (lane.buffer) heap_caps_free(lane.buffer);
    if (lane.stack) heap_caps_free(lane.stack);
    if (lane.tcb) heap_caps_free(lane.tcb);
    if (lane.go) vSemaphoreDelete(lane.go);
    if (lane.ready) vSemaphoreDelete(lane.ready);
    if (lane.gone) vSemaphoreDelete(lane.gone);
    lane.buffer = nullptr;
    lane.stack = nullptr;
    lane.tcb = nullptr;
    lane.go = lane.ready = lane.gone = nullptr;
}

void BambuRangeReader::close() {
    quiesce();
    for (Lane& lane : lanes_) stopLane(lane);
    open_ = false;
    data_ = nullptr;
    len_ = pos_ = 0;
    rangeLength_ = 0;
}

void BambuRangeReader::quiesce() {
    for (Lane& lane : lanes_) {
        if (!lane.busy) continue;
        // Bounded by the lane's request deadline.
        xSemaphoreTake(lane.ready, portMAX_DELAY);
        lane.busy = false;
    }
}

void BambuRangeReader::seek(uint32_t offset, uint32_t length) {
    quiesce();
    rangeOffset_ = offset;
    rangeLength_ = length;
    chunkCount_ = (length + CHUNK_SIZE - 1) / CHUNK_SIZE;
    nextChunk_ = 0;
    started_ = false;
    data_ = nullptr;
    len_ = pos_ = 0;
}

size_t BambuRangeReader::readBytes(uint8_t* out, size_t len) {
    size_t done = 0;
    while (done < len) {
        const int b = readByte();
        if (b < 0) break;
        out[done++] = static_cast<uint8_t>(b);
    }
    return done;
}

bool BambuRangeReader::fetchTail(uint32_t maxLen, const uint8_t** data, size_t* len) {
    if (failed_ || !open_ || maxLen == 0 || maxLen > CHUNK_SIZE) return false;
    seek(0, 0);
    Lane& lane = lanes_[0];
    size_t got = 0;
    requests_++;
    if (!request(lane, url_, 0, maxLen, true, &got)) {
        laneFailed(lane);
        return false;
    }
    fileSize_ = lane.fileSize;
    bytesFetched_ += got;
    *data = lane.buffer;
    *len = got;
    return true;
}

void BambuRangeReader::assign(size_t laneIndex, uint32_t chunk) {
    Lane& lane = lanes_[laneIndex];
    lane.offset = rangeOffset_ + chunk * static_cast<uint32_t>(CHUNK_SIZE);
    const uint32_t left = rangeLength_ - chunk * static_cast<uint32_t>(CHUNK_SIZE);
    lane.length = left < CHUNK_SIZE ? left : static_cast<uint32_t>(CHUNK_SIZE);
    lane.busy = true;
    xSemaphoreGive(lane.go);
}

void BambuRangeReader::laneEntry(void* param) {
    Lane& lane = *static_cast<Lane*>(param);
    for (;;) {
        xSemaphoreTake(lane.go, portMAX_DELAY);
        if (lane.quit) break;
        size_t got = 0;
        lane.ok = request(lane, lane.owner->url_, lane.offset, lane.length, false, &got);
        xSemaphoreGive(lane.ready);
    }
    // The reader deletes this task: a task that deletes itself is cleaned up
    // later by the idle task, after its stack has been freed.
    xSemaphoreGive(lane.gone);
    vTaskSuspend(nullptr);
}

int BambuRangeReader::refill() {
    if (failed_ || !open_) return FAILED;
    if (!started_) {
        started_ = true;
        if (chunkCount_ == 1) return fetchSingle();
        for (size_t i = 0; i < LANES && i < chunkCount_; i++) assign(i, static_cast<uint32_t>(i));
    } else if (chunkCount_ > 1 && nextChunk_ > 0) {
        // The chunk just used frees its lane for that lane's next chunk.
        const uint32_t used = nextChunk_ - 1;
        if (used + LANES < chunkCount_) assign(used % LANES, used + static_cast<uint32_t>(LANES));
    }
    if (nextChunk_ >= chunkCount_) return END;

    Lane& lane = lanes_[nextChunk_ % LANES];
    if (xSemaphoreTake(lane.ready, pdMS_TO_TICKS(LANE_WAIT_MS)) != pdTRUE) {
        fail("download stalled at chunk %lu of %lu", static_cast<unsigned long>(nextChunk_),
             static_cast<unsigned long>(chunkCount_));
        failed_ = true;
        return FAILED;
    }
    lane.busy = false;
    requests_++;
    if (!lane.ok) {
        laneFailed(lane);
        return FAILED;
    }
    if (!sameFile(lane.fileSize)) return FAILED;
    bytesFetched_ += lane.length;
    data_ = lane.buffer;
    len_ = lane.length;
    pos_ = 0;
    nextChunk_++;
    return data_[pos_++];
}

int BambuRangeReader::fetchSingle() {
    Lane& lane = lanes_[0];
    size_t got = 0;
    requests_++;
    if (!request(lane, url_, rangeOffset_, rangeLength_, false, &got)) {
        laneFailed(lane);
        return FAILED;
    }
    if (!sameFile(lane.fileSize)) return FAILED;
    bytesFetched_ += got;
    data_ = lane.buffer;
    len_ = got;
    pos_ = 0;
    nextChunk_ = 1;
    return data_[pos_++];
}

bool BambuRangeReader::sameFile(uint32_t answeredSize) {
    if (fileSize_ == 0) fileSize_ = answeredSize;
    if (answeredSize == fileSize_) return true;
    fail("the print file changed size from %lu to %lu bytes during the download",
         static_cast<unsigned long>(fileSize_), static_cast<unsigned long>(answeredSize));
    failed_ = true;
    return false;
}

bool BambuRangeReader::request(Lane& lane, const char* url, uint32_t offset, uint32_t length, bool tail,
                               size_t* got) {
    lane.fileSize = 0;
    lane.otaStop = false;
    const UpdateHold hold;
    if (!hold.entered) {
        lane.otaStop = true;
        laneFail(lane, "stopped for a firmware update");
        // A kept-alive connection must not wait out the update either.
        lane.tls.stop();
        return false;
    }
    const uint32_t started = millis();
    char range[48];
    if (tail) {
        snprintf(range, sizeof(range), "bytes=-%lu", static_cast<unsigned long>(length));
    } else {
        snprintf(range, sizeof(range), "bytes=%lu-%lu", static_cast<unsigned long>(offset),
                 static_cast<unsigned long>(offset + length - 1));
    }
    bool ok = false;
    const char* wanted[] = {"Content-Range"};
    if (!lane.http.begin(lane.tls, url)) {
        laneFail(lane, "bad link");
        return false;
    }
    lane.http.collectHeaders(wanted, 1);
    lane.http.addHeader("Range", range);
    const int code = lane.http.GET();
    const int size = lane.http.getSize();
    BambuDownloadRules::ContentRange answered = {};
    if (WebServerManager::getInstance().otaExclusive()) {
        // The update started while this request was being answered.
        lane.otaStop = true;
        laneFail(lane, "%s stopped for a firmware update", range);
    } else if (code != 206) {
        // 200 would be the whole file: the server ignored the range.
        laneFail(lane, "%s answered HTTP %d", range, code);
    } else if (size <= 0 || static_cast<size_t>(size) > CHUNK_SIZE ||
               (!tail && static_cast<uint32_t>(size) != length)) {
        laneFail(lane, "%s answered %d bytes", range, size);
    } else if (!BambuDownloadRules::parseContentRange(lane.http.header("Content-Range").c_str(), &answered)) {
        laneFail(lane, "%s answered without a usable Content-Range", range);
    } else if (tail ? !BambuDownloadRules::answersTail(answered, length, static_cast<uint32_t>(size))
                    : !BambuDownloadRules::answersRange(answered, offset, offset + length - 1,
                                                        static_cast<uint32_t>(size))) {
        laneFail(lane, "%s answered bytes %lu-%lu/%lu", range, static_cast<unsigned long>(answered.first),
                 static_cast<unsigned long>(answered.last), static_cast<unsigned long>(answered.total));
    } else {
        // Take what has arrived and wait for the rest: a TLS read with
        // nothing pending returns at once instead of blocking.
        WiFiClient* stream = lane.http.getStreamPtr();
        size_t done = 0;
        uint32_t lastData = millis();
        const char* stopped = nullptr;
        while (done < static_cast<size_t>(size)) {
            if (WebServerManager::getInstance().otaExclusive()) {
                lane.otaStop = true;
                stopped = "stopped for a firmware update";
                break;
            }
            if (millis() - started > REQUEST_DEADLINE_MS) {
                stopped = "took too long";
                break;
            }
            const int available = stream->available();
            if (available > 0) {
                const size_t want = static_cast<size_t>(size) - done;
                const int n = stream->read(lane.buffer + done,
                                           static_cast<size_t>(available) < want ? static_cast<size_t>(available) : want);
                if (n <= 0) break;
                done += static_cast<size_t>(n);
                lastData = millis();
            } else if (!stream->connected() || millis() - lastData > READ_TIMEOUT_MS) {
                break;
            } else {
                vTaskDelay(1);
            }
        }
        if (done == static_cast<size_t>(size)) {
            lane.fileSize = answered.total;
            *got = done;
            ok = true;
        } else {
            laneFail(lane, "%s %s after %u of %d bytes", range, stopped ? stopped : "stalled",
                     static_cast<unsigned>(done), size);
        }
    }
    lane.http.end();
    // A connection left in the middle of an answer cannot carry the next
    // request, and one stopped for a firmware update must let go of its memory.
    if (!ok) lane.tls.stop();
    return ok;
}

void BambuRangeReader::laneFailed(const Lane& lane) {
    fail("%s", lane.error);
    failed_ = true;
    if (lane.otaStop) otaStopped_ = true;
}

void BambuRangeReader::laneFail(Lane& lane, const char* format, ...) {
    va_list args;
    va_start(args, format);
    vsnprintf(lane.error, sizeof(lane.error), format, args);
    va_end(args);
}

void BambuRangeReader::fail(const char* format, ...) {
    va_list args;
    va_start(args, format);
    vsnprintf(error_, sizeof(error_), format, args);
    va_end(args);
}

#endif // SPOOLSENSE_BAMBU
