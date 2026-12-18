#ifndef BAMBU_JSON_SCAN_H
#define BAMBU_JSON_SCAN_H

#include <cstddef>
#include <cstdint>
#include <cstring>

// BambuJsonScan — reads the values out of a JSON document that arrives in
// chunks, without holding the document or building a tree (issue #387).
//
// A Bambu printer sends its whole status about once a second, 17 KB of JSON on
// a P3C, and only a few dozen values in it matter. The scanner walks the bytes
// once and hands every string, number, true, false and null to a callback,
// together with where the value sits.
//
// Position: depth() containers are open around the value and level 0 is the
// outermost. An object level gives key(level): the position of the member's
// name in the caller's key table, or NO_KEY for a name that is not in it. An
// array level gives index(level). No name is stored per level.
//
// Values:
//   strings   unescaped into the caller's buffer and NUL-terminated. \uXXXX
//             becomes UTF-8, and a surrogate pair (\uD83D\uDE00) becomes the
//             one four-byte character it stands for. \u0000 and a surrogate
//             half without its other half become '?', so the text never
//             holds a NUL before its end. Bytes above 0x7F pass through
//             unchecked.
//   numbers   checked against the JSON grammar and handed over as text.
// A value longer than the buffer is cut at the last whole character that fits
// and flagged truncated; a truncated value is never a complete one.
//
// Limits: a container nested deeper than MAX_DEPTH is skipped, not refused.
// Its brackets and strings are followed so the scan stays in step, but nothing
// in it is reported and nothing in it is checked; skipped() tells, so a
// caller can refuse to vouch for such a document. Only a subtree that goes
// MAX_SKIP levels deeper still is refused. Array indexes stop counting at
// INDEX_MAX. The key table holds fewer than 65535 names, none longer than
// KEY_MAX.
//
// The bytes come from the network. Anything that is not JSON puts the scanner
// in a failed state that only reset() leaves, and no input makes it write or
// read outside its buffers. Values seen before the failure have already been
// handed over, so act on a document only once finish() has returned true.
//
// A second, optional callback tells when an object or an array opens. It is
// called with the new container already counted in depth(), so the levels
// below the last say where it sits; a caller that collects a list uses it to
// start the list afresh when a document names the same key twice. It is not
// called for a container that is skipped.
//
// Pure logic: no heap, no Arduino. The callbacks must not call feed(),
// finish() or reset().

enum class BambuJsonType : uint8_t { String, Number, True, False, Null };

struct BambuJsonValue {
    BambuJsonType type;
    const char* text;  // NUL-terminated; gone when the callback returns
    size_t length;
    bool truncated;
};

enum class BambuJsonError : uint8_t {
    None,
    Unexpected,   // a byte that cannot come next
    ControlChar,  // a raw byte below 0x20 inside a string
    BadEscape,
    BadNumber,
    BadLiteral,
    Trailing,     // something follows the document
    Incomplete,   // the input ended inside the document
    TooDeep,
};

class BambuJsonScan {
public:
    using ValueFn = void (*)(void* context, const BambuJsonScan& scan, const BambuJsonValue& value);
    using OpenFn = void (*)(void* context, const BambuJsonScan& scan);

    static constexpr size_t MAX_DEPTH = 16;
    static constexpr size_t KEY_MAX = 32;
    static constexpr uint16_t MAX_SKIP = 0xFFFF;
    static constexpr uint16_t NO_KEY = 0xFFFF;
    static constexpr uint16_t NO_INDEX = 0xFFFF;
    static constexpr uint16_t INDEX_MAX = 0xFFFE;

    BambuJsonScan(const char* const* keys, size_t keyCount, char* buffer, size_t capacity,
                  ValueFn onValue, void* context)
        : keys_(keys), keyCount_(keyCount), buffer_(buffer), capacity_(buffer ? capacity : 0),
          onValue_(onValue), context_(context) {}

    // Called with the same context as the value callback.
    void setOpenFn(OpenFn onOpen) { onOpen_ = onOpen; }

    // Starts a new document.
    void reset() {
        state_ = State::Value;
        error_ = BambuJsonError::None;
        offset_ = 0;
        depth_ = 0;
        skipped_ = false;
    }

    // False once the document has failed; the rest of the input is ignored.
    bool feed(const char* data, size_t len) {
        for (size_t i = 0; i < len && state_ != State::Failed; i++) {
            step(static_cast<uint8_t>(data[i]));
            if (state_ != State::Failed) offset_++;
        }
        return state_ != State::Failed;
    }

    // Call when the input has ended. True when it was exactly one document.
    bool finish() {
        if (state_ == State::Number) endNumber();
        if (state_ != State::Done && state_ != State::Failed) fail(BambuJsonError::Incomplete);
        return state_ == State::Done;
    }

    bool done() const { return state_ == State::Done; }
    bool failed() const { return state_ == State::Failed; }
    BambuJsonError error() const { return error_; }
    // Where the document went wrong, counted in bytes from its start.
    size_t errorOffset() const { return offset_; }

    // A subtree went past MAX_DEPTH: it was skipped and its bytes were not checked.
    bool skipped() const { return skipped_; }

    size_t depth() const { return depth_; }
    bool isArray(size_t level) const { return level < depth_ && ((arrays_ >> level) & 1u) != 0; }
    uint16_t key(size_t level) const {
        return level < depth_ && !isArray(level) ? path_[level] : NO_KEY;
    }
    uint16_t index(size_t level) const { return isArray(level) ? path_[level] : NO_INDEX; }

    // -1 when c is not a hex digit.
    static int hexValue(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    // Length of the longest prefix of s[0..len) that does not end inside a
    // UTF-8 character. Text that is not UTF-8 is left as it is.
    static size_t utf8Whole(const char* s, size_t len) {
        size_t lead = len;
        size_t tail = 0;
        while (lead > 0 && tail < 3 && isContinuation(s[lead - 1])) {
            lead--;
            tail++;
        }
        if (lead == 0) return len;
        const uint8_t first = static_cast<uint8_t>(s[lead - 1]);
        const size_t need = first >= 0xF0 ? 4 : first >= 0xE0 ? 3 : first >= 0xC0 ? 2 : 1;
        if (tail + 1 >= need) return len;
        return lead - 1;
    }

private:
    enum class State : uint8_t {
        Value, ValueOrEnd, Key, KeyOrEnd, Colon, AfterValue,
        String, Escape, Unicode, Number, Literal,
        Skip, SkipString, SkipEscape,
        Done, Failed,
    };
    enum class Num : uint8_t { Sign, Zero, Int, FracStart, Frac, ExpStart, ExpSign, Exp, None };

    static_assert(MAX_DEPTH <= 32, "arrays_ keeps one bit per level");

    const char* const* keys_;
    size_t keyCount_;
    char* buffer_;
    size_t capacity_;
    ValueFn onValue_;
    void* context_;
    OpenFn onOpen_ = nullptr;

    State state_ = State::Value;
    BambuJsonError error_ = BambuJsonError::None;
    size_t offset_ = 0;

    size_t depth_ = 0;
    uint32_t arrays_ = 0;            // bit per level: set when the level is an array
    uint16_t path_[MAX_DEPTH] = {};  // per level: key id, or index of the current element
    uint16_t skipDepth_ = 0;         // containers open beyond MAX_DEPTH
    bool skipped_ = false;

    size_t valueLen_ = 0;
    bool truncated_ = false;

    char key_[KEY_MAX] = {};
    size_t keyLen_ = 0;
    bool keyLong_ = false;
    bool inKey_ = false;

    Num num_ = Num::None;
    const char* literal_ = "";
    size_t literalPos_ = 0;
    BambuJsonType literalType_ = BambuJsonType::Null;
    uint16_t hex_ = 0;
    uint8_t hexCount_ = 0;
    uint16_t high_ = 0;  // a high surrogate waiting for its low half, 0 when none

    static bool isSpace(uint8_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
    static bool isDigit(uint8_t c) { return c >= '0' && c <= '9'; }
    static bool isContinuation(char c) { return (static_cast<uint8_t>(c) & 0xC0) == 0x80; }

    void fail(BambuJsonError error) {
        error_ = error;
        state_ = State::Failed;
    }

    void step(uint8_t c) {
        switch (state_) {
            case State::Value:
            case State::ValueOrEnd: beginValue(c); break;
            case State::Key:
            case State::KeyOrEnd:   beginKey(c); break;
            case State::Colon:      colon(c); break;
            case State::AfterValue: afterValue(c); break;
            case State::String:     stringByte(c); break;
            case State::Escape:     escapeByte(c); break;
            case State::Unicode:    unicodeByte(c); break;
            case State::Number:     numberByte(c); break;
            case State::Literal:    literalByte(c); break;
            case State::Skip:       skipByte(c); break;
            case State::SkipString: skipStringByte(c); break;
            case State::SkipEscape: state_ = State::SkipString; break;
            case State::Done:       if (!isSpace(c)) fail(BambuJsonError::Trailing); break;
            case State::Failed:     break;
        }
    }

    void beginValue(uint8_t c) {
        if (isSpace(c)) return;
        switch (c) {
            case '{': open(false); return;
            case '[': open(true); return;
            case '"': beginString(false); return;
            case 't': beginLiteral("true", BambuJsonType::True); return;
            case 'f': beginLiteral("false", BambuJsonType::False); return;
            case 'n': beginLiteral("null", BambuJsonType::Null); return;
            case ']':
                // "[]" is an array; "[1,]" is not.
                if (state_ == State::ValueOrEnd) close(true);
                else fail(BambuJsonError::Unexpected);
                return;
            default: break;
        }
        const Num first = c == '-' ? Num::Sign : c == '0' ? Num::Zero : isDigit(c) ? Num::Int : Num::None;
        if (first == Num::None) {
            fail(BambuJsonError::Unexpected);
            return;
        }
        num_ = first;
        state_ = State::Number;
        beginText(false);
        put(c);
    }

    void beginKey(uint8_t c) {
        if (isSpace(c)) return;
        if (c == '"') beginString(true);
        else if (c == '}' && state_ == State::KeyOrEnd) close(false);
        else fail(BambuJsonError::Unexpected);
    }

    void colon(uint8_t c) {
        if (isSpace(c)) return;
        if (c == ':') state_ = State::Value;
        else fail(BambuJsonError::Unexpected);
    }

    void afterValue(uint8_t c) {
        if (isSpace(c)) return;
        if (c == ']') {
            close(true);
        } else if (c == '}') {
            close(false);
        } else if (c != ',') {
            fail(BambuJsonError::Unexpected);
        } else if (isArray(depth_ - 1)) {
            if (path_[depth_ - 1] < INDEX_MAX) path_[depth_ - 1]++;
            state_ = State::Value;
        } else {
            state_ = State::Key;
        }
    }

    void open(bool array) {
        if (depth_ == MAX_DEPTH) {
            skipped_ = true;
            skipDepth_ = 1;
            state_ = State::Skip;
            return;
        }
        const uint32_t bit = uint32_t{1} << depth_;
        arrays_ = array ? (arrays_ | bit) : (arrays_ & ~bit);
        path_[depth_] = array ? 0 : NO_KEY;
        depth_++;
        state_ = array ? State::ValueOrEnd : State::KeyOrEnd;
        if (onOpen_) onOpen_(context_, *this);
    }

    // Every caller is inside a container, so depth_ is at least 1 here.
    void close(bool array) {
        if (isArray(depth_ - 1) != array) {
            fail(BambuJsonError::Unexpected);
            return;
        }
        depth_--;
        valueDone();
    }

    void valueDone() { state_ = depth_ == 0 ? State::Done : State::AfterValue; }

    void beginText(bool key) {
        inKey_ = key;
        high_ = 0;
        if (key) {
            keyLen_ = 0;
            keyLong_ = false;
        } else {
            valueLen_ = 0;
            truncated_ = false;
        }
    }

    void beginString(bool key) {
        beginText(key);
        state_ = State::String;
    }

    // All of the bytes or none: a character is never stored in part, and
    // nothing is stored after the first one that did not fit.
    void put(const char* bytes, size_t n) {
        if (inKey_) {
            if (keyLen_ + n > KEY_MAX) {
                keyLong_ = true;
                return;
            }
            memcpy(key_ + keyLen_, bytes, n);
            keyLen_ += n;
            return;
        }
        if (truncated_) return;
        if (valueLen_ + n >= capacity_) {
            truncated_ = true;
            return;
        }
        memcpy(buffer_ + valueLen_, bytes, n);
        valueLen_ += n;
    }

    void put(uint8_t c) {
        const char byte = static_cast<char>(c);
        put(&byte, 1);
    }

    // Only a \u escape can bring the low half, so anything else that comes
    // next leaves a waiting high surrogate without one.
    void dropHigh() {
        if (high_ == 0) return;
        high_ = 0;
        put('?');
    }

    void stringByte(uint8_t c) {
        if (c == '\\') {
            state_ = State::Escape;
            return;
        }
        dropHigh();
        if (c == '"') endString();
        else if (c < 0x20) fail(BambuJsonError::ControlChar);
        else put(c);
    }

    void escapeByte(uint8_t c) {
        state_ = State::String;
        if (c != 'u') dropHigh();
        switch (c) {
            case '"':
            case '\\':
            case '/': put(c); return;
            case 'b': put('\b'); return;
            case 'f': put('\f'); return;
            case 'n': put('\n'); return;
            case 'r': put('\r'); return;
            case 't': put('\t'); return;
            case 'u':
                hex_ = 0;
                hexCount_ = 0;
                state_ = State::Unicode;
                return;
            default: fail(BambuJsonError::BadEscape);
        }
    }

    void unicodeByte(uint8_t c) {
        const int digit = hexValue(static_cast<char>(c));
        if (digit < 0) {
            fail(BambuJsonError::BadEscape);
            return;
        }
        hex_ = static_cast<uint16_t>((hex_ << 4) | digit);
        if (++hexCount_ < 4) return;
        state_ = State::String;
        putCodePoint(hex_);
    }

    void putCodePoint(uint16_t cp) {
        const uint16_t high = high_;
        high_ = 0;
        const bool low = cp >= 0xDC00 && cp <= 0xDFFF;
        if (high != 0 && low) {
            putPair(high, cp);
            return;
        }
        if (high != 0) put('?');
        if (cp >= 0xD800 && cp <= 0xDBFF) {
            high_ = cp;
        } else if (cp == 0 || low) {
            put('?');
        } else if (cp < 0x80) {
            put(static_cast<uint8_t>(cp));
        } else if (cp < 0x800) {
            const char bytes[2] = {static_cast<char>(0xC0 | (cp >> 6)), static_cast<char>(0x80 | (cp & 0x3F))};
            put(bytes, 2);
        } else {
            const char bytes[3] = {static_cast<char>(0xE0 | (cp >> 12)),
                                   static_cast<char>(0x80 | ((cp >> 6) & 0x3F)),
                                   static_cast<char>(0x80 | (cp & 0x3F))};
            put(bytes, 3);
        }
    }

    void putPair(uint16_t high, uint16_t low) {
        const uint32_t cp = 0x10000u + ((uint32_t{high} - 0xD800u) << 10) + (uint32_t{low} - 0xDC00u);
        const char bytes[4] = {static_cast<char>(0xF0 | (cp >> 18)), static_cast<char>(0x80 | ((cp >> 12) & 0x3F)),
                               static_cast<char>(0x80 | ((cp >> 6) & 0x3F)), static_cast<char>(0x80 | (cp & 0x3F))};
        put(bytes, 4);
    }

    void endString() {
        if (inKey_) {
            path_[depth_ - 1] = findKey();
            state_ = State::Colon;
            return;
        }
        emit(BambuJsonType::String);
        valueDone();
    }

    // A name in the document never holds a NUL, so a table name shorter than
    // it fails the comparison before keys_[i][keyLen_] is read.
    uint16_t findKey() const {
        if (keyLong_) return NO_KEY;
        for (size_t i = 0; i < keyCount_; i++) {
            if (strncmp(keys_[i], key_, keyLen_) == 0 && keys_[i][keyLen_] == '\0') {
                return static_cast<uint16_t>(i);
            }
        }
        return NO_KEY;
    }

    static Num numberNext(Num at, uint8_t c) {
        const bool digit = isDigit(c);
        const bool exponent = c == 'e' || c == 'E';
        switch (at) {
            case Num::Sign:      return c == '0' ? Num::Zero : digit ? Num::Int : Num::None;
            case Num::Zero:      return c == '.' ? Num::FracStart : exponent ? Num::ExpStart : Num::None;
            case Num::Int:       return digit ? Num::Int : c == '.' ? Num::FracStart : exponent ? Num::ExpStart : Num::None;
            case Num::FracStart: return digit ? Num::Frac : Num::None;
            case Num::Frac:      return digit ? Num::Frac : exponent ? Num::ExpStart : Num::None;
            case Num::ExpStart:  return digit ? Num::Exp : (c == '+' || c == '-') ? Num::ExpSign : Num::None;
            case Num::ExpSign:
            case Num::Exp:       return digit ? Num::Exp : Num::None;
            case Num::None:      break;
        }
        return Num::None;
    }

    // A number has no closing byte: the byte that ends it belongs to what
    // follows and is looked at again once the number is handed over. If the
    // number was bad, step() no longer does anything.
    void numberByte(uint8_t c) {
        const Num next = numberNext(num_, c);
        if (next != Num::None) {
            num_ = next;
            put(c);
            return;
        }
        endNumber();
        step(c);
    }

    void endNumber() {
        if (num_ != Num::Zero && num_ != Num::Int && num_ != Num::Frac && num_ != Num::Exp) {
            fail(BambuJsonError::BadNumber);
            return;
        }
        emit(BambuJsonType::Number);
        valueDone();
    }

    void beginLiteral(const char* word, BambuJsonType type) {
        literal_ = word;
        literalPos_ = 1;
        literalType_ = type;
        state_ = State::Literal;
    }

    void literalByte(uint8_t c) {
        if (c != static_cast<uint8_t>(literal_[literalPos_])) {
            fail(BambuJsonError::BadLiteral);
            return;
        }
        if (literal_[++literalPos_] != '\0') return;
        const BambuJsonValue value{literalType_, literal_, literalPos_, false};
        if (onValue_) onValue_(context_, *this, value);
        valueDone();
    }

    void skipByte(uint8_t c) {
        if (c == '"') {
            state_ = State::SkipString;
        } else if (c == '{' || c == '[') {
            if (skipDepth_ == MAX_SKIP) fail(BambuJsonError::TooDeep);
            else skipDepth_++;
        } else if (c == '}' || c == ']') {
            if (--skipDepth_ == 0) state_ = State::AfterValue;
        }
    }

    void skipStringByte(uint8_t c) {
        if (c == '"') state_ = State::Skip;
        else if (c == '\\') state_ = State::SkipEscape;
    }

    void emit(BambuJsonType type) {
        const char* text = "";
        if (capacity_ > 0) {
            if (truncated_) valueLen_ = utf8Whole(buffer_, valueLen_);
            buffer_[valueLen_] = '\0';
            text = buffer_;
        }
        const BambuJsonValue value{type, text, valueLen_, truncated_};
        if (onValue_) onValue_(context_, *this, value);
    }
};

#endif // BAMBU_JSON_SCAN_H
