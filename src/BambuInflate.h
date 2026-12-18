#ifndef BAMBU_INFLATE_H
#define BAMBU_INFLATE_H

#include <cstddef>
#include <cstdint>
#include <cstring>

// BambuInflate — unpacks a raw DEFLATE stream (RFC 1951), which is how the
// gcode sits inside a Bambu .gcode.3mf (issue #388).
//
// Pull model: run() asks for one input byte at a time through readByte, so the
// caller can wait for the network inside it, and hands the output to write()
// each time the window has filled and once at the end. Neither the packed nor
// the unpacked file is ever held in memory.
//
// readByte returns 0..255, or a negative number when there is no more input.
// After a negative answer it is not called again. No byte past the last one of
// the stream is asked for, so bytesIn() is the exact packed length and can be
// compared with the size in the zip directory.
//
// write() gets at most WINDOW_SIZE bytes, valid only during the call, and is
// not called at all for an empty output. When run() fails, what is still in
// the window is not written: bytesOut() counts only what write() accepted.
// A stream can unpack to about a thousand times its size, so a caller that
// knows the expected size should return false from write() once it is passed.
//
// The object is the work area: 3632 bytes on the ESP32-S3, mostly the two
// Huffman tables. Keep it and the window off the task stack (static or heap).
// The decode path itself needs under 400 bytes of stack, not counting what the
// two callbacks use.
//
// The stream comes from the network, so every table and symbol is checked and
// a bad one ends the run with BadData: unknown block type, stored length that
// fails its own check, code lengths that are over-subscribed, incomplete or
// repeat past their table, a length or distance symbol outside the format, a
// distance that reaches before the first output byte.
//
// Pure logic: no heap, no Arduino.

class BambuInflate {
public:
    static constexpr size_t WINDOW_SIZE = 32768;

    enum class Result : uint8_t {
        Ok,
        InputEnded,   // readByte ran dry before the final block was complete
        BadData,
        WriteFailed,  // write() returned false
    };

    using ReadByteFn = int (*)(void* ctx);
    using WriteFn = bool (*)(void* ctx, const uint8_t* data, size_t len);

    // window must hold WINDOW_SIZE bytes. Each call starts a new stream.
    Result run(uint8_t* window, ReadByteFn readByte, void* readCtx, WriteFn write, void* writeCtx) {
        window_ = window;
        readByte_ = readByte;
        readCtx_ = readCtx;
        write_ = write;
        writeCtx_ = writeCtx;
        bitBuf_ = 0;
        bitCount_ = 0;
        pos_ = 0;
        bytesIn_ = 0;
        bytesOut_ = 0;
        ended_ = false;

        bool last = false;
        while (!last) {
            if (!need(3)) return Result::InputEnded;
            last = take(1) != 0;
            Result r = Result::BadData;
            switch (take(2)) {
                case 0: r = stored(); break;
                case 1: r = fixed(); break;
                case 2: r = dynamic(); break;
                default: break;
            }
            if (r != Result::Ok) return r;
        }
        return flush() ? Result::Ok : Result::WriteFailed;
    }

    uint64_t bytesIn() const { return bytesIn_; }
    uint64_t bytesOut() const { return bytesOut_; }

private:
    static constexpr size_t WINDOW_MASK = WINDOW_SIZE - 1;
    static constexpr int MAX_BITS = 15;
    static constexpr int LITLEN_CODES = 288;      // the fixed code names 286 and 287 too
    static constexpr int MAX_LITLEN_COUNT = 286;  // most a dynamic block may declare
    static constexpr int LENGTH_SYMBOLS = 29;
    static constexpr int DIST_SYMBOLS = 30;       // also the most any table holds
    static constexpr int CODE_LENGTH_CODES = 19;
    static constexpr int END_OF_BLOCK = 256;

    // Codes of up to FAST_BITS bits are found with one table look-up; longer
    // ones, which a Huffman code makes rare, are walked bit by bit.
    static constexpr uint32_t FAST_BITS = 9;
    static constexpr uint32_t FAST_SIZE = 1u << FAST_BITS;
    static constexpr uint32_t SYMBOL_BITS = 9;
    static constexpr uint32_t SYMBOL_MASK = (1u << SYMBOL_BITS) - 1;

    static constexpr int SYMBOL_ENDED = -1;
    static constexpr int SYMBOL_BAD = -2;

    static constexpr uint16_t LENGTH_BASE[LENGTH_SYMBOLS] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27,
        31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static constexpr uint8_t LENGTH_EXTRA[LENGTH_SYMBOLS] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
        2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static constexpr uint16_t DIST_BASE[DIST_SYMBOLS] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
        193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static constexpr uint8_t DIST_EXTRA[DIST_SYMBOLS] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
        6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    static constexpr uint8_t CODE_LENGTH_ORDER[CODE_LENGTH_CODES] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

    struct Huffman {
        uint16_t fast[FAST_SIZE];       // (code length << SYMBOL_BITS) | symbol, 0 = no short code
        uint16_t count[MAX_BITS + 1];   // codes of each length
        uint16_t symbol[LITLEN_CODES];  // symbols ordered by code
    };

    uint8_t* window_ = nullptr;
    ReadByteFn readByte_ = nullptr;
    void* readCtx_ = nullptr;
    WriteFn write_ = nullptr;
    void* writeCtx_ = nullptr;

    uint32_t bitBuf_ = 0;    // input bits not used yet, the next one lowest
    uint32_t bitCount_ = 0;
    size_t pos_ = 0;         // next free byte in the window
    uint64_t bytesIn_ = 0;
    uint64_t bytesOut_ = 0;  // handed to write(); what sits in the window is not counted
    bool ended_ = false;

    Huffman litlen_;
    Huffman dist_;
    uint8_t lengths_[LITLEN_CODES + DIST_SYMBOLS];

    static Result symbolError(int sym) {
        return sym == SYMBOL_ENDED ? Result::InputEnded : Result::BadData;
    }

    // Fewer than 16 bits are held when this is called, so the byte always fits.
    bool pull() {
        if (ended_) return false;
        const int b = readByte_(readCtx_);
        if (b < 0) {
            ended_ = true;
            return false;
        }
        bitBuf_ |= static_cast<uint32_t>(b) << bitCount_;
        bitCount_ += 8;
        bytesIn_++;
        return true;
    }

    // n is 16 at most.
    bool need(uint32_t n) {
        while (bitCount_ < n) {
            if (!pull()) return false;
        }
        return true;
    }

    void drop(uint32_t n) {
        bitBuf_ >>= n;
        bitCount_ -= n;
    }

    uint32_t take(uint32_t n) {
        const uint32_t value = bitBuf_ & ((1u << n) - 1);
        drop(n);
        return value;
    }

    bool flush() {
        if (pos_ == 0) return true;
        if (!write_(writeCtx_, window_, pos_)) return false;
        bytesOut_ += pos_;
        pos_ = 0;
        return true;
    }

    bool put(uint8_t value) {
        window_[pos_++] = value;
        return pos_ < WINDOW_SIZE || flush();
    }

    // The source may overlap the bytes being written (distance 1 repeats one
    // byte), so this copies forwards one byte at a time.
    bool copy(uint32_t distance, uint32_t len) {
        size_t from = (pos_ - distance) & WINDOW_MASK;
        while (len > 0) {
            size_t run = len;
            if (run > WINDOW_SIZE - pos_) run = WINDOW_SIZE - pos_;
            if (run > WINDOW_SIZE - from) run = WINDOW_SIZE - from;
            uint8_t* to = window_ + pos_;
            const uint8_t* source = window_ + from;
            for (size_t i = 0; i < run; i++) to[i] = source[i];
            pos_ += run;
            from = (from + run) & WINDOW_MASK;
            len -= static_cast<uint32_t>(run);
            if (pos_ == WINDOW_SIZE && !flush()) return false;
        }
        return true;
    }

    static uint32_t reverseBits(uint32_t code, uint32_t len) {
        uint32_t reversed = 0;
        for (uint32_t i = 0; i < len; i++) reversed |= ((code >> i) & 1u) << (len - 1 - i);
        return reversed;
    }

    // Builds the table for n code lengths. Returns 0 for a complete code, a
    // positive number when codes are left unused and a negative number when
    // the lengths ask for more codes than exist; the table is then not usable.
    static int build(Huffman& h, const uint8_t* lengths, int n) {
        memset(h.count, 0, sizeof(h.count));
        for (int i = 0; i < n; i++) h.count[lengths[i]]++;
        int left = 1;
        for (int len = 1; len <= MAX_BITS; len++) {
            left = (left << 1) - h.count[len];
            if (left < 0) return left;
        }

        uint16_t offset[MAX_BITS + 1];
        offset[1] = 0;
        for (int len = 1; len < MAX_BITS; len++) offset[len + 1] = static_cast<uint16_t>(offset[len] + h.count[len]);
        for (int i = 0; i < n; i++) {
            if (lengths[i] != 0) h.symbol[offset[lengths[i]]++] = static_cast<uint16_t>(i);
        }

        memset(h.fast, 0, sizeof(h.fast));
        uint32_t code = 0;
        int index = 0;
        for (uint32_t len = 1; len <= FAST_BITS; len++) {
            for (int k = 0; k < h.count[len]; k++, code++) {
                const uint16_t entry = static_cast<uint16_t>((len << SYMBOL_BITS) | h.symbol[index++]);
                for (uint32_t slot = reverseBits(code, len); slot < FAST_SIZE; slot += 1u << len) h.fast[slot] = entry;
            }
            code <<= 1;
        }
        return left;
    }

    // A literal/length or distance code that is not complete is accepted in
    // two cases only: it has no codes at all (a block of literals needs no
    // distances), or one single code of one bit. Neither can be the outcome
    // of over-subscribed lengths.
    static bool buildChecked(Huffman& h, const uint8_t* lengths, int n) {
        if (build(h, lengths, n) == 0) return true;
        return h.count[0] == n || (h.count[0] == n - 1 && h.count[1] == 1);
    }

    // The table is looked up with the bits at hand, padded with zeros. An
    // entry no longer than the bits at hand is the real code; anything else
    // means the code needs another byte. That is what keeps the reader from
    // asking for a byte the stream does not have.
    int decode(const Huffman& h) {
        for (;;) {
            const uint32_t entry = h.fast[bitBuf_ & (FAST_SIZE - 1)];
            const uint32_t len = entry >> SYMBOL_BITS;
            if (len != 0 && len <= bitCount_) {
                drop(len);
                return static_cast<int>(entry & SYMBOL_MASK);
            }
            if (len == 0 && bitCount_ >= FAST_BITS) break;
            if (!pull()) break;
        }
        return decodeLong(h);
    }

    // Canonical walk: one more bit per round, and the codes of each length
    // form one run of consecutive values.
    int decodeLong(const Huffman& h) {
        int code = 0;
        int first = 0;
        int index = 0;
        for (uint32_t len = 1; len <= static_cast<uint32_t>(MAX_BITS); len++) {
            if (!need(len)) return SYMBOL_ENDED;
            code |= static_cast<int>((bitBuf_ >> (len - 1)) & 1u);
            const int count = h.count[len];
            if (code - count < first) {
                drop(len);
                return h.symbol[index + (code - first)];
            }
            index += count;
            first = (first + count) << 1;
            code <<= 1;
        }
        return SYMBOL_BAD;
    }

    Result stored() {
        drop(bitCount_ & 7u);
        if (!need(16)) return Result::InputEnded;
        const uint32_t len = take(16);
        if (!need(16)) return Result::InputEnded;
        if (take(16) != (len ^ 0xFFFFu)) return Result::BadData;
        for (uint32_t i = 0; i < len; i++) {
            if (!need(8)) return Result::InputEnded;
            if (!put(static_cast<uint8_t>(take(8)))) return Result::WriteFailed;
        }
        return Result::Ok;
    }

    Result fixed() {
        memset(lengths_, 8, 144);
        memset(lengths_ + 144, 9, 112);
        memset(lengths_ + 256, 7, 24);
        memset(lengths_ + 280, 8, 8);
        // The fixed distance code has 32 codes of five bits, but the last two
        // stand for nothing. Left out of the table, they fail like any other
        // code that was never assigned.
        memset(lengths_ + LITLEN_CODES, 5, DIST_SYMBOLS);
        build(litlen_, lengths_, LITLEN_CODES);
        build(dist_, lengths_ + LITLEN_CODES, DIST_SYMBOLS);
        return codes();
    }

    Result dynamic() {
        if (!need(14)) return Result::InputEnded;
        const int litlenCount = static_cast<int>(take(5)) + 257;
        const int distCount = static_cast<int>(take(5)) + 1;
        const int orderCount = static_cast<int>(take(4)) + 4;
        if (litlenCount > MAX_LITLEN_COUNT || distCount > DIST_SYMBOLS) return Result::BadData;

        memset(lengths_, 0, CODE_LENGTH_CODES);
        for (int i = 0; i < orderCount; i++) {
            if (!need(3)) return Result::InputEnded;
            lengths_[CODE_LENGTH_ORDER[i]] = static_cast<uint8_t>(take(3));
        }
        // The code that spells out the two tables has to be complete.
        if (build(litlen_, lengths_, CODE_LENGTH_CODES) != 0) return Result::BadData;

        const Result r = readLengths(litlenCount + distCount);
        if (r != Result::Ok) return r;
        if (lengths_[END_OF_BLOCK] == 0) return Result::BadData;  // the block could never end
        if (!buildChecked(litlen_, lengths_, litlenCount)) return Result::BadData;
        if (!buildChecked(dist_, lengths_ + litlenCount, distCount)) return Result::BadData;
        return codes();
    }

    // Reads the code lengths of both tables as one list; a repeat may run
    // from the first table into the second but not past the end.
    Result readLengths(int total) {
        int index = 0;
        while (index < total) {
            const int sym = decode(litlen_);
            if (sym < 0) return symbolError(sym);
            if (sym < 16) {
                lengths_[index++] = static_cast<uint8_t>(sym);
                continue;
            }
            uint8_t value = 0;
            uint32_t extraBits = 7;
            int repeat = 11;
            if (sym == 16) {
                if (index == 0) return Result::BadData;  // nothing to repeat yet
                value = lengths_[index - 1];
                extraBits = 2;
                repeat = 3;
            } else if (sym == 17) {
                extraBits = 3;
                repeat = 3;
            }
            if (!need(extraBits)) return Result::InputEnded;
            repeat += static_cast<int>(take(extraBits));
            if (index + repeat > total) return Result::BadData;
            while (repeat-- > 0) lengths_[index++] = value;
        }
        return Result::Ok;
    }

    Result codes() {
        for (;;) {
            int sym = decode(litlen_);
            if (sym < 0) return symbolError(sym);
            if (sym < END_OF_BLOCK) {
                if (!put(static_cast<uint8_t>(sym))) return Result::WriteFailed;
                continue;
            }
            if (sym == END_OF_BLOCK) return Result::Ok;
            sym -= END_OF_BLOCK + 1;
            if (sym >= LENGTH_SYMBOLS) return Result::BadData;
            if (!need(LENGTH_EXTRA[sym])) return Result::InputEnded;
            const uint32_t len = LENGTH_BASE[sym] + take(LENGTH_EXTRA[sym]);

            const int distSym = decode(dist_);
            if (distSym < 0) return symbolError(distSym);
            if (!need(DIST_EXTRA[distSym])) return Result::InputEnded;
            const uint32_t distance = DIST_BASE[distSym] + take(DIST_EXTRA[distSym]);
            // Until the window has been written out once, pos_ is all the
            // output there is.
            if (distance > pos_ && bytesOut_ == 0) return Result::BadData;
            if (!copy(distance, len)) return Result::WriteFailed;
        }
    }
};

static_assert(sizeof(BambuInflate) <= 4096, "BambuInflate work area grew past what its header promises");

#endif // BAMBU_INFLATE_H
