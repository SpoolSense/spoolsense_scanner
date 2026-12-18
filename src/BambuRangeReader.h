#ifndef BAMBU_RANGE_READER_H
#define BAMBU_RANGE_READER_H

#ifdef SPOOLSENSE_BAMBU

#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

// BambuRangeReader — reads byte ranges of a file over https (issue #388).
//
// The print file a Bambu printer announces is a zip of a few megabytes up to
// tens of megabytes, far more than fits in memory, and only one entry of it is
// wanted. The reader fetches a requested range in chunks of CHUNK_SIZE and
// hands the bytes out one at a time, so a pull-style unzip can run straight
// off the network with bounded memory.
//
// A long range is fetched over LANES connections at once. The ESP32's TCP
// receive window is 5.7 KB with no window scaling, so one connection to a
// server 70 ms away cannot pass about 80 KB/s whatever the link allows;
// several connections side by side are the only way past that. Lane n fetches
// chunks n, n + LANES, n + 2 * LANES and so on, and each lane holds one chunk
// until the reader has used it, so memory stays at LANES chunks. A range of
// one chunk is fetched on the caller's task.
//
// Internal memory is the scarce part: each connection in flight costs about
// 10 KB of it in network buffers, whatever this class does. So the lane
// tasks keep their stacks in PSRAM, which the framework allows as long as a
// lane never writes flash; a lane only talks to the network.
//
// The shared HTTP mutex is not taken: this build has PSRAM for the TLS
// sessions, and holding the mutex for a download of minutes would time out
// Spoolman and the web pages. A download stops when a firmware update starts,
// also in the middle of a chunk, and the update waits until no request is in
// flight (WebServerManager::enterUnlockedRequest).

class BambuRangeReader {
public:
    static constexpr size_t CHUNK_SIZE = 256 * 1024;
    static constexpr size_t LANES = 3;
    static constexpr size_t URL_MAX = 768;

    BambuRangeReader() = default;
    ~BambuRangeReader() { close(); }
    BambuRangeReader(const BambuRangeReader&) = delete;
    BambuRangeReader& operator=(const BambuRangeReader&) = delete;

    // Allocates the chunk buffers and remembers the link. False when the link
    // is too long or there is no memory.
    bool open(const char* url);
    void close();

    // Fetches the last maxLen bytes of the file (all of it when it is shorter)
    // and learns the file size from the answer. The bytes stay valid until the
    // next seek() or read. maxLen must not exceed CHUNK_SIZE.
    bool fetchTail(uint32_t maxLen, const uint8_t** data, size_t* len);

    // Selects the bytes [offset, offset + length) for reading. Nothing is
    // fetched until the first read.
    void seek(uint32_t offset, uint32_t length);

    // 0..255, or a negative value: END when the range is used up, FAILED on a
    // network error (see lastError()).
    static constexpr int END = -1;
    static constexpr int FAILED = -2;
    int readByte() {
        if (pos_ < len_) return data_[pos_++];
        return refill();
    }
    size_t readBytes(uint8_t* out, size_t len);

    // Size of the whole file, known after the first answer. 0 until then.
    uint32_t fileSize() const { return fileSize_; }
    uint32_t bytesFetched() const { return bytesFetched_; }
    uint32_t requests() const { return requests_; }
    const char* lastError() const { return error_; }
    // The last failure was a request stopped or refused for a firmware
    // update, not a problem with the file or the server.
    bool stoppedForOta() const { return otaStopped_; }

private:
    static constexpr uint32_t READ_TIMEOUT_MS = 10000;
    static constexpr uint32_t HANDSHAKE_TIMEOUT_S = 15;
    // A request ends by this time after it started, however slowly the
    // server sends, so every wait for a lane is bounded.
    static constexpr uint32_t REQUEST_DEADLINE_MS = 60000;
    // A lane ends every request by its own deadline; this only guards a lane that hangs.
    static constexpr uint32_t LANE_WAIT_MS = 180000;
    static constexpr uint32_t LANE_STACK = 10240;  // a TLS handshake runs on each lane's task
    static constexpr BaseType_t LANE_CORE = 0;     // the unzip runs on core 1

    struct Lane {
        BambuRangeReader* owner = nullptr;
        WiFiClientSecure tls;
        HTTPClient http;
        uint8_t* buffer = nullptr;
        StackType_t* stack = nullptr;       // PSRAM
        StaticTask_t* tcb = nullptr;        // internal memory, as FreeRTOS requires
        TaskHandle_t task = nullptr;
        SemaphoreHandle_t go = nullptr;     // reader -> lane: fetch your chunk, or quit
        SemaphoreHandle_t ready = nullptr;  // lane -> reader: chunk fetched or failed
        SemaphoreHandle_t gone = nullptr;   // lane -> reader: about to park for good
        uint32_t offset = 0;
        uint32_t length = 0;
        uint32_t fileSize = 0;
        bool busy = false;  // reader's view: a chunk is assigned and not collected
        bool ok = false;
        bool quit = false;
        bool otaStop = false;  // the last request ended for a firmware update
        char error[96] = {};
    };

    static void laneEntry(void* lane);
    // One request on this lane's connection, body into its buffer: the bytes
    // [offset, offset + length), or with tail set the last `length` bytes of
    // the file. Sets lane.fileSize from this answer only.
    static bool request(Lane& lane, const char* url, uint32_t offset, uint32_t length, bool tail, size_t* got);
    static void laneFail(Lane& lane, const char* format, ...) __attribute__((format(printf, 2, 3)));

    int refill();
    int fetchSingle();
    // False, with the reader failed, when an answer gives another file size than the first.
    bool sameFile(uint32_t answeredSize);
    bool startLane(Lane& lane);
    void stopLane(Lane& lane);
    // Waits until no lane is fetching, so lane 0's connection and every buffer are the caller's.
    void quiesce();
    void assign(size_t laneIndex, uint32_t chunk);
    void laneFailed(const Lane& lane);
    void fail(const char* format, ...) __attribute__((format(printf, 2, 3)));

    Lane lanes_[LANES];
    char url_[URL_MAX] = {};
    bool open_ = false;

    const uint8_t* data_ = nullptr;  // the chunk being handed out
    size_t len_ = 0;
    size_t pos_ = 0;

    uint32_t rangeOffset_ = 0;
    uint32_t rangeLength_ = 0;
    uint32_t chunkCount_ = 0;
    uint32_t nextChunk_ = 0;  // next chunk to hand out
    bool started_ = false;

    uint32_t fileSize_ = 0;
    uint32_t bytesFetched_ = 0;
    uint32_t requests_ = 0;
    bool failed_ = false;
    bool otaStopped_ = false;
    char error_[96] = {};
};

#endif // SPOOLSENSE_BAMBU
#endif // BAMBU_RANGE_READER_H
