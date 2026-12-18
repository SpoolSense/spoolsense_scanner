// Streaming JSON scanner tests — #387. Every document is scanned whole and in
// chunks of 1, 3 and 7 bytes and the four results must be the same; documents
// that are refused are compared with a small recursive checker written here.
#include "BambuJsonScan.h"
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

using Error = BambuJsonError;

static const char* const KEYS[] = {
    "a", "b", "layer", "layer_num", "", "caf\xC3\xA9",
    "k2345678901234567890123456789012",   // exactly KEY_MAX bytes
    "k23456789012345678901234567890123",  // one more: can never match
    "k\xF0\x9F\x98\x80",
};
static const size_t KEY_COUNT = sizeof(KEYS) / sizeof(KEYS[0]);

struct Result {
    std::string values;
    bool ok = false;
    bool fedOk = false;
    Error error = Error::None;
    size_t offset = 0;
    bool skipped = false;
    bool operator==(const Result& o) const {
        return values == o.values && ok == o.ok && fedOk == o.fedOk && error == o.error && offset == o.offset &&
               skipped == o.skipped;
    }
};

static int callbackFaults = 0;

// One value per entry: path, '=', type letter and text, '~' when truncated.
static void record(void* context, const BambuJsonScan& scan, const BambuJsonValue& v) {
    std::string& out = *static_cast<std::string*>(context);
    for (size_t level = 0; level < scan.depth(); level++) {
        if (scan.isArray(level)) {
            out += "[" + std::to_string(scan.index(level)) + "]";
            if (scan.key(level) != BambuJsonScan::NO_KEY) callbackFaults++;
        } else {
            const uint16_t key = scan.key(level);
            out += key == BambuJsonScan::NO_KEY ? std::string(".?") : "." + std::string(KEYS[key]);
            if (scan.index(level) != BambuJsonScan::NO_INDEX) callbackFaults++;
        }
    }
    if (scan.key(scan.depth()) != BambuJsonScan::NO_KEY || scan.index(scan.depth()) != BambuJsonScan::NO_INDEX ||
        scan.isArray(scan.depth())) {
        callbackFaults++;
    }
    if (strlen(v.text) != v.length) callbackFaults++;
    out += "=";
    switch (v.type) {
        case BambuJsonType::String: out += "s:" + std::string(v.text, v.length); break;
        case BambuJsonType::Number: out += "n:" + std::string(v.text, v.length); break;
        case BambuJsonType::True:   out += "true"; break;
        case BambuJsonType::False:  out += "false"; break;
        case BambuJsonType::Null:   out += "null"; break;
    }
    if (v.type == BambuJsonType::True && strcmp(v.text, "true") != 0) callbackFaults++;
    if (v.type == BambuJsonType::False && strcmp(v.text, "false") != 0) callbackFaults++;
    if (v.type == BambuJsonType::Null && strcmp(v.text, "null") != 0) callbackFaults++;
    if (v.truncated) out += "~";
    out += "|";
}

// The buffer is a heap block of exactly `capacity` bytes, so a sanitizer
// build sees any write past it.
static Result scanChunked(const std::string& doc, size_t chunk, size_t capacity) {
    std::vector<char> buffer(capacity);
    Result r;
    BambuJsonScan scan(KEYS, KEY_COUNT, capacity ? buffer.data() : nullptr, capacity, &record, &r.values);
    r.fedOk = true;
    const size_t step = chunk ? chunk : (doc.size() ? doc.size() : 1);
    for (size_t i = 0; i < doc.size(); i += step) {
        const size_t n = doc.size() - i < step ? doc.size() - i : step;
        r.fedOk = scan.feed(doc.data() + i, n);
    }
    r.ok = scan.finish();
    r.error = scan.error();
    r.offset = scan.errorOffset();
    r.skipped = scan.skipped();
    if (r.ok != scan.done() || r.ok == scan.failed()) callbackFaults++;
    return r;
}

static int chunkMismatches = 0;

static Result scan(const std::string& doc, size_t capacity = 64) {
    const Result whole = scanChunked(doc, 0, capacity);
    for (size_t chunk : {size_t{1}, size_t{3}, size_t{7}}) {
        if (!(scanChunked(doc, chunk, capacity) == whole)) {
            chunkMismatches++;
            printf("  chunk %zu differs for: %.60s\n", chunk, doc.c_str());
        }
    }
    return whole;
}

static bool gives(const std::string& doc, const std::string& values, size_t capacity = 64) {
    const Result r = scan(doc, capacity);
    if (r.ok && r.error == Error::None && r.values == values) return true;
    printf("  got ok=%d error=%d values=%s\n", r.ok, static_cast<int>(r.error), r.values.c_str());
    return false;
}

static bool fails(const std::string& doc, Error error) {
    const Result r = scan(doc);
    if (!r.ok && r.error == error) return true;
    printf("  got ok=%d error=%d for: %s\n", r.ok, static_cast<int>(r.error), doc.c_str());
    return false;
}

static std::string nested(size_t levels, const std::string& inner) {
    return std::string(levels, '[') + inner + std::string(levels, ']');
}

static std::string zeroPath(size_t levels) {
    std::string path;
    for (size_t i = 0; i < levels; i++) path += "[0]";
    return path;
}

static void testTokenTypes() {
    CHECK(gives("\"hi\"", "=s:hi|"), "a string at the root");
    CHECK(gives("\"\"", "=s:|"), "an empty string");
    CHECK(gives("42", "=n:42|"), "a number at the root ends with the input");
    CHECK(gives("true", "=true|"), "true");
    CHECK(gives("false", "=false|"), "false");
    CHECK(gives("null", "=null|"), "null");
    CHECK(gives("{}", ""), "an empty object reports nothing");
    CHECK(gives("[]", ""), "an empty array reports nothing");
    CHECK(gives("{\"a\":\"x\",\"b\":7,\"layer\":true,\"layer_num\":false,\"zz\":null}",
                ".a=s:x|.b=n:7|.layer=true|.layer_num=false|.?=null|"),
          "every type as an object member, with its key");
    CHECK(gives("[\"x\",7,true,false,null]", "[0]=s:x|[1]=n:7|[2]=true|[3]=false|[4]=null|"),
          "every type as an array element, with its index");
}

static void testPaths() {
    CHECK(gives("{\"a\":{\"b\":[10,{\"layer\":[[1,2],3]},\"s\"],\"zz\":{\"a\":1}},\"b\":2}",
                ".a.b[0]=n:10|.a.b[1].layer[0][0]=n:1|.a.b[1].layer[0][1]=n:2|.a.b[1].layer[1]=n:3|"
                ".a.b[2]=s:s|.a.?.a=n:1|.b=n:2|"),
          "paths through objects and arrays; an unknown key still has a place");
    CHECK(gives("[[1],[2,3],[],[4]]", "[0][0]=n:1|[1][0]=n:2|[1][1]=n:3|[3][0]=n:4|"),
          "the index restarts in every array and counts empty ones");
    CHECK(gives("{\"a\":[1],\"b\":{\"a\":2},\"a\":3}", ".a[0]=n:1|.b.a=n:2|.a=n:3|"),
          "a level is an array or an object as the document goes, and a repeated key is reported again");
    CHECK(gives("[{\"a\":1},{\"b\":2},{\"a\":3}]", "[0].a=n:1|[1].b=n:2|[2].a=n:3|"),
          "objects inside an array carry the element's index");
}

static void testKeys() {
    CHECK(gives("{\"lay\":1,\"layer\":2,\"layer_\":3,\"layer_num\":4,\"layer_nums\":5}",
                ".?=n:1|.layer=n:2|.?=n:3|.layer_num=n:4|.?=n:5|"),
          "a key matches a whole table name, never a prefix either way");
    CHECK(gives("{\"\":1}", ".=n:1|"), "an empty key matches an empty table name");
    CHECK(gives("{\"A\":1,\" a\":2}", ".?=n:1|.?=n:2|"), "keys are compared exactly");
    CHECK(gives("{\"\\u0061\":1,\"l\\u0061yer\":2,\"caf\\u00e9\":3,\"caf\xC3\xA9\":4}",
                ".a=n:1|.layer=n:2|.caf\xC3\xA9=n:3|.caf\xC3\xA9=n:4|"),
          "escapes in a key are resolved before it is looked up");
    CHECK(gives("{\"k2345678901234567890123456789012\":1}", ".k2345678901234567890123456789012=n:1|"),
          "a key of exactly KEY_MAX bytes is matched");
    CHECK(gives("{\"k23456789012345678901234567890123\":1}", ".?=n:1|"),
          "a longer key is unknown even when the table lists it");
    CHECK(gives("{\"" + std::string(5000, 'a') + "\":1,\"a\":2}", ".?=n:1|.a=n:2|"),
          "a huge key is unknown and leaves the next one intact");
    CHECK(gives("{\"k234567890123456789012345678901\\u00e9\\u00e9\":1,\"a\":2}", ".?=n:1|.a=n:2|"),
          "a key that outgrows the buffer inside a multi-byte character is unknown");
    CHECK(gives("{\"a\":{\"zz\":{\"a\":1}}}", ".a.?.a=n:1|"), "an unknown key in the middle of a path");

    std::string values;
    BambuJsonScan noTable(nullptr, 0, nullptr, 0, &record, &values);
    const char* doc = "{\"a\":[1]}";
    noTable.feed(doc, strlen(doc));
    CHECK(noTable.finish() && values == ".?[0]=n:~|", "without a key table every key is unknown");

    values.clear();
    BambuJsonScan noBuffer(KEYS, KEY_COUNT, nullptr, 64, &record, &values);
    noBuffer.feed("[\"text\",12,\"\"]", 14);
    CHECK(noBuffer.finish() && values == "[0]=s:~|[1]=n:~|[2]=s:|", "a missing buffer holds nothing, whatever size was given");

    BambuJsonScan noCallback(KEYS, KEY_COUNT, nullptr, 0, nullptr, nullptr);
    noCallback.feed(doc, strlen(doc));
    CHECK(noCallback.finish(), "without a callback the document is still checked");
}

static void testEscapes() {
    CHECK(gives("\"a\\\"b\\\\c\\/d\"", "=s:a\"b\\c/d|"), "quote, backslash and slash");
    CHECK(gives("\"\\b\\f\\n\\r\\t\"", "=s:\b\f\n\r\t|"), "the five control escapes");
    CHECK(gives("\"\\u0041\\u007a\\u007F\"", "=s:Az\x7F|"), "\\u below 0x80 is one byte");
    CHECK(gives("\"\\u0080\\u00e9\\u07FF\"", "=s:\xC2\x80\xC3\xA9\xDF\xBF|"), "\\u below 0x800 is two bytes");
    CHECK(gives("\"\\u0800\\u20AC\\uFFFF\"", "=s:\xE0\xA0\x80\xE2\x82\xAC\xEF\xBF\xBF|"), "the rest is three bytes");
    CHECK(gives("\"\\uaBcD\"", "=s:\xEA\xAF\x8D|"), "hex digits in either case");
    CHECK(gives("\"a\\u0000b\"", "=s:a?b|"), "\\u0000 becomes '?' and never a NUL in the text");
    CHECK(gives("\"\\uD83D\\uDE00\"", "=s:\xF0\x9F\x98\x80|"), "a surrogate pair becomes one four-byte character");
    CHECK(gives("\"\\uD800\\uDC00\\uDBFF\\uDFFF\\udbff\\udc00\"", "=s:\xF0\x90\x80\x80\xF4\x8F\xBF\xBF\xF4\x8F\xB0\x80|"),
          "the first and the last pair: U+10000 and U+10FFFF");
    CHECK(gives("\"\\uD840\\uDC00\\uD8BF\\uDFFF\\uD83C\\uDF89\"", "=s:\xF0\xA0\x80\x80\xF0\xBF\xBF\xBF\xF0\x9F\x8E\x89|"),
          "pairs from the other planes: U+20000, U+3FFFF, U+1F389");
    CHECK(gives("\"a\\uD83D\"", "=s:a?|") && gives("\"\\uD83Dx\"", "=s:?x|") && gives("\"\\uD83D\\n\"", "=s:?\n|") &&
          gives("\"\\uD83D\\u0041\"", "=s:?A|") && gives("\"\\uD83D\\\\\"", "=s:?\\|"),
          "a high half followed by anything but a low half becomes '?'");
    CHECK(gives("\"\\uDE00\"", "=s:?|") && gives("\"\\uDE00\\uD83D\"", "=s:??|") && gives("\"x\\uDC00y\\uDFFFz\"", "=s:x?y?z|"),
          "a low half on its own becomes '?'");
    CHECK(gives("\"\\uD83D\\uD83D\\uDE00\"", "=s:?\xF0\x9F\x98\x80|") && gives("\"\\uDE00\\uD83D\\uDE00\"", "=s:?\xF0\x9F\x98\x80|") &&
          gives("\"\\uD800\\uDBFF\"", "=s:??|") && gives("\"\\uD83D\\uDE00\\uDE00\"", "=s:\xF0\x9F\x98\x80?|"),
          "only a high half directly before a low half makes a pair");
    CHECK(gives("\"\\uDBFF\\uE000\"", "=s:?\xEE\x80\x80|") && gives("\"\\uD800\\uD7FF\"", "=s:?\xED\x9F\xBF|") &&
          gives("\"\\uDBFF\\uDBFF\\uDC00\"", "=s:?\xF4\x8F\xB0\x80|") && gives("\"\\uDC00\\uDC00\"", "=s:??|"),
          "the halves end exactly at DBFF and DFFF");
    CHECK(gives("[\"\\uD83D\",\"\\uDE00\",\"a\"]", "[0]=s:?|[1]=s:?|[2]=s:a|"), "a pair does not reach across two strings");
    CHECK(gives("{\"k\\uD83D\\uDE00\":1,\"k\\uD83D\":2}", ".k\xF0\x9F\x98\x80=n:1|.?=n:2|"), "a pair in a key is the same key");
    CHECK(fails("\"\\uD83D\\uZZZZ\"", Error::BadEscape) && fails("\"\\uD83D\\q\"", Error::BadEscape) &&
          fails("\"\\uD83D", Error::Incomplete),
          "a document that goes wrong after a high half still fails");
    CHECK(gives("\"\\uD7FF\\uDFFF\\uD800\\uE000\"", "=s:\xED\x9F\xBF??\xEE\x80\x80|"),
          "only D800 to DFFF are surrogates");
    CHECK(gives("\"\\u000a\\u001F\"", "=s:\n\x1F|"), "an escaped control character is allowed");
    CHECK(gives("\"\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\x7F\"", "=s:\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\x7F|"),
          "raw UTF-8 and 0x7F pass through");
    CHECK(gives("\"\xFF\x80\"", "=s:\xFF\x80|"), "bytes that are not UTF-8 pass through unchecked");
    CHECK(gives("\"{[,:]}\"", "=s:{[,:]}|"), "structural characters inside a string are text");
    CHECK(gives("[\"\\\\\",\"\\\\\\\"\",1]", "[0]=s:\\|[1]=s:\\\"|[2]=n:1|"),
          "an escaped backslash does not escape the quote after it");

    CHECK(fails("\"\\x41\"", Error::BadEscape), "\\x is not an escape");
    CHECK(fails("\"\\'\"", Error::BadEscape), "\\' is not an escape");
    CHECK(fails("\"\\U0041\"", Error::BadEscape), "\\U is not an escape");
    CHECK(fails("\"\\u12G4\"", Error::BadEscape), "\\u needs hex digits");
    CHECK(fails("\"\\u12\"", Error::BadEscape), "\\u needs four digits");
    CHECK(fails("\"\\u 041\"", Error::BadEscape), "\\u takes no blank");
    CHECK(fails("{\"\\q\":1}", Error::BadEscape), "a bad escape in a key");
}

static void testNumbers() {
    for (const char* n : {"0", "-0", "7", "123", "-45", "1.5", "0.001", "-0.5", "10.25", "1e5", "1E5",
                          "1e+5", "1e-5", "0e0", "1.5e10", "-0.0E-0", "12345678901234567890", "1.0e+007"}) {
        const std::string text = n;
        const bool ok = gives(text, "=n:" + text + "|") && gives(" " + text + " ", "=n:" + text + "|") &&
                        gives("[" + text + "]", "[0]=n:" + text + "|") &&
                        gives("[" + text + "," + text + " ]", "[0]=n:" + text + "|[1]=n:" + text + "|") &&
                        gives("{\"a\":" + text + "}", ".a=n:" + text + "|") &&
                        gives("{\"a\":" + text + "\n,\"b\":" + text + "\t}", ".a=n:" + text + "|.b=n:" + text + "|");
        CHECK(ok, (std::string("number ") + n + " alone, padded, in an array and in an object").c_str());
    }
    for (const char* n : {"-", "1.", "1.e5", "1e", "1E+", "1e-", "-.5", "--1", "-a", "- 1", "1.5e", "0.e1", "-e1"}) {
        const std::string text = n;
        const bool ok = fails("[" + text + "]", Error::BadNumber) && fails("{\"a\":" + text + "}", Error::BadNumber) &&
                        fails(text, Error::BadNumber) && fails(text + " ", Error::BadNumber);
        CHECK(ok, (std::string("not a number: ") + n).c_str());
    }
    for (const char* n : {"01", "00", "-01", "1.2.3", "1e5.5", "1e5e5", "0x10", "1a", "1+2", "1-2", "0.1.", "1_000", "1e+5+"}) {
        const std::string text = n;
        const bool ok = fails("[" + text + "]", Error::Unexpected) && fails(text, Error::Trailing);
        CHECK(ok, (std::string("a number followed by junk: ") + n).c_str());
    }
    for (const char* n : {"+1", ".5", "Infinity", "NaN", "inf", "e5", "$1"}) {
        CHECK(fails(std::string("[") + n + "]", Error::Unexpected) && fails(n, Error::Unexpected),
              (std::string("not the start of a value: ") + n).c_str());
    }
    CHECK(fails("[nan]", Error::BadLiteral), "nan starts like null and is refused");
}

static void testLiterals() {
    CHECK(gives("[true,false,null]", "[0]=true|[1]=false|[2]=null|"), "literals end without a blank");
    CHECK(gives("{\"a\":true}", ".a=true|"), "a literal ends at the closing brace");
    CHECK(fails("tru", Error::Incomplete), "a literal cut short");
    CHECK(fails("[tru]", Error::BadLiteral), "a literal cut short inside an array");
    CHECK(fails("truth", Error::BadLiteral), "truth");
    CHECK(fails("[falsy]", Error::BadLiteral), "falsy");
    CHECK(fails("[nul]", Error::BadLiteral), "nul");
    CHECK(fails("[nulL]", Error::BadLiteral), "literals are lower case to the end");
    CHECK(fails("[tRue]", Error::BadLiteral), "literals are lower case throughout");
    CHECK(fails("True", Error::Unexpected), "True");
    CHECK(fails("truex", Error::Trailing), "a literal with a tail at the root");
    CHECK(fails("[truex]", Error::Unexpected), "a literal with a tail inside an array");
    CHECK(fails("[nulll]", Error::Unexpected), "one letter too many");
}

static void testEmptyAndWhitespace() {
    CHECK(gives("[[],{}]", ""), "empty containers as elements");
    CHECK(gives("{\"a\":{},\"b\":[]}", ""), "empty containers as members");
    CHECK(gives("[[[]]]", ""), "nested empty arrays");
    CHECK(gives("[{},1]", "[1]=n:1|"), "an empty object still takes an index");
    CHECK(gives(" \t\r\n{ \t\r\n\"a\" \t\r\n: \t\r\n[ \t\r\n1 \t\r\n, \t\r\n\"x\" \t\r\n] \t\r\n, \t\r\n\"b\" : { } } \t\r\n",
                ".a[0]=n:1|.a[1]=s:x|"),
          "blanks, tabs and line ends between all tokens");
    CHECK(gives("{}\n", ""), "a line end after the document");
    CHECK(gives("[ ]", "") && gives("{ }", ""), "blanks inside empty containers");
    CHECK(gives("\" a \\t b \"", "=s: a \t b |"), "blanks inside a string are kept");
    CHECK(fails("", Error::Incomplete), "no input");
    CHECK(fails(" \n\t ", Error::Incomplete), "only blanks");
    CHECK(fails("[1\f]", Error::Unexpected), "a form feed is not a blank");
    CHECK(fails("[1\v]", Error::Unexpected), "a vertical tab is not a blank");
    CHECK(fails("[\xC2\xA0]", Error::Unexpected), "a no-break space is not a blank");
}

static void testDepth() {
    const size_t max = BambuJsonScan::MAX_DEPTH;
    CHECK(gives(nested(max, "1"), zeroPath(max) + "=n:1|"), "a value MAX_DEPTH containers down is reported");
    CHECK(gives(nested(max + 1, "1"), ""), "one container deeper is skipped, not refused");
    CHECK(gives(nested(max + 40, "{\"a\":\"x\"}"), ""), "much deeper still scans");

    const std::string deep = "[6,{\"a\":\"]}\",\"b\":\"\\\"]\\\\\"},[[\"[\"]],-1.5e3,true]";
    CHECK(gives(nested(max, "5," + deep + ",7,[8],9"),
                zeroPath(max) + "=n:5|" + zeroPath(max - 1) + "[2]=n:7|" + zeroPath(max - 1) + "[4]=n:9|"),
          "values around a skipped subtree keep their place; brackets and quotes in its strings do not count");

    std::string objects;
    for (size_t i = 0; i < max; i++) objects += "{\"a\":";
    const std::string closing(max, '}');
    std::string path;
    for (size_t i = 0; i < max; i++) path += ".a";
    CHECK(gives(objects + "1" + closing, path + "=n:1|"), "MAX_DEPTH objects down");
    CHECK(gives(objects + "{\"a\":1}" + closing, ""), "an object one deeper is skipped");
    CHECK(gives("{\"b\":" + objects + "[1]" + closing + ",\"a\":2}", ".a=n:2|"),
          "after a skipped subtree the scan is back in step");

    CHECK(gives(nested(max, "[@ nonsense : , tru \x01]"), ""), "what is inside a skipped subtree is not checked");
    CHECK(!scan(nested(max, "1")).skipped && scan(nested(max, "[]")).skipped && scan(nested(max, "[@]")).skipped &&
          scan(nested(max + 1, "")).skipped && scan("{\"b\":" + objects + "[1]" + closing + ",\"a\":2}").skipped,
          "skipped() tells a document that had a subtree skipped, checked or not");
    CHECK(!scan(nested(max, "1") + "x").skipped && !scan(nested(max - 1, "[1],[2]")).skipped,
          "and stays false for a document that stayed within MAX_DEPTH");
    CHECK(fails(nested(max, "[\"]"), Error::Incomplete), "an open string in a skipped subtree swallows the rest");
    CHECK(fails(std::string(max + 3, '[') + std::string(max + 2, ']'), Error::Incomplete),
          "a skipped subtree still has to close");
    CHECK(fails(std::string(max + 1, '[') + std::string(max + 2, ']'), Error::Trailing),
          "one close too many after a skipped subtree");
    CHECK(fails(std::string(max + 1, '[') + "]" + std::string(max - 1, ']') + "}", Error::Unexpected),
          "the tracked levels are checked again once the skipped subtree has closed");
    CHECK(fails(nested(max, "[1] 2"), Error::Unexpected), "a comma is needed after a skipped subtree");

    const size_t skipMax = BambuJsonScan::MAX_SKIP;
    CHECK(scan(nested(max + skipMax, "")).ok, "MAX_SKIP levels below the limit still scan");
    CHECK(fails(nested(max + skipMax + 1, ""), Error::TooDeep), "one more is refused");
    const Result tooDeep = scan(std::string(max + skipMax + 100, '['));
    CHECK(!tooDeep.ok && tooDeep.error == Error::TooDeep && tooDeep.offset == max + skipMax,
          "the refusal names the bracket that went too deep");
}

static void testTruncation() {
    CHECK(gives("\"1234567\"", "=s:1234567|", 8), "a string that just fits is whole");
    CHECK(gives("\"12345678\"", "=s:1234567~|", 8), "one byte more is cut and flagged");
    CHECK(gives("\"" + std::string(5000, 'x') + "\"", "=s:xxxxxxx~|", 8), "a very long string");
    CHECK(gives("[\"123456789\",\"ab\",\"12345678\",\"\"]", "[0]=s:1234567~|[1]=s:ab|[2]=s:1234567~|[3]=s:|", 8),
          "the flag belongs to one value only");
    CHECK(gives("1234567", "=n:1234567|", 8) && gives("12345678", "=n:1234567~|", 8) &&
          gives("[-1.5e300]", "[0]=n:-1.5e30~|", 8),
          "a number that does not fit is flagged too");
    CHECK(gives("[true,false,null]", "[0]=true|[1]=false|[2]=null|", 2), "literals do not use the buffer");

    CHECK(gives("\"12345\xC3\xA9\"", "=s:12345\xC3\xA9|", 8), "a two-byte character that just fits");
    CHECK(gives("\"123456\xC3\xA9\"", "=s:123456~|", 8), "a raw two-byte character is never cut in half");
    CHECK(gives("\"12345\xE2\x82\xAC\"", "=s:12345~|", 8), "nor a three-byte one");
    CHECK(gives("\"1234\xF0\x9F\x98\x80\"", "=s:1234~|", 8), "nor a four-byte one");
    CHECK(gives("\"123\xF0\x9F\x98\x80\"", "=s:123\xF0\x9F\x98\x80|", 8), "a four-byte character that just fits");
    CHECK(gives("\"123456\\u00e9\"", "=s:123456~|", 8), "an escaped character is stored whole or not at all");
    CHECK(gives("\"12345\\u20ac\"", "=s:12345~|", 8), "also a three-byte one");
    CHECK(gives("\"1234\\u20ac\"", "=s:1234\xE2\x82\xAC|", 8), "an escaped three-byte character that just fits");
    CHECK(gives("\"123456\\u00e9x\"", "=s:123456~|", 8), "nothing is stored after the first character that did not fit");
    CHECK(gives("\"1234567\\n\"", "=s:1234567~|", 8), "an escape past the end is dropped");
    CHECK(gives("\"123\\uD83D\\uDE00\"", "=s:123\xF0\x9F\x98\x80|", 8) && gives("\"1234\\uD83D\\uDE00\"", "=s:1234~|", 8) &&
          gives("\"1234\\uD83D\\uDE00x\"", "=s:1234~|", 8) && gives("\"1234567\\uD83D\"", "=s:1234567~|", 8),
          "an escaped pair is stored whole or not at all, and so is the '?' of a lone half");

    CHECK(gives("[\"\",\"a\",12,true]", "[0]=s:|[1]=s:~|[2]=n:~|[3]=true|", 1), "a one-byte buffer holds only the empty string");
    CHECK(gives("[\"\",\"a\",12,true]", "[0]=s:|[1]=s:~|[2]=n:~|[3]=true|", 0), "no buffer at all is safe");

    using S = BambuJsonScan;
    CHECK(S::utf8Whole("abc", 3) == 3 && S::utf8Whole("abc", 0) == 0, "utf8Whole: ASCII is whole");
    CHECK(S::utf8Whole("a\xC3\xA9", 3) == 3 && S::utf8Whole("a\xC3\xA9", 2) == 1, "utf8Whole: two bytes");
    CHECK(S::utf8Whole("a\xE2\x82\xAC", 4) == 4 && S::utf8Whole("a\xE2\x82\xAC", 3) == 1 &&
          S::utf8Whole("a\xE2\x82\xAC", 2) == 1,
          "utf8Whole: three bytes");
    CHECK(S::utf8Whole("\xF0\x9F\x98\x80", 4) == 4 && S::utf8Whole("\xF0\x9F\x98\x80", 3) == 0 &&
          S::utf8Whole("\xF0\x9F\x98\x80", 2) == 0 && S::utf8Whole("\xF0\x9F\x98\x80", 1) == 0,
          "utf8Whole: four bytes");
    CHECK(S::utf8Whole("\x80\x80", 2) == 2 && S::utf8Whole("a\x80\x80\x80\x80", 5) == 5 && S::utf8Whole("a\x80", 2) == 2,
          "utf8Whole: text that is not UTF-8 is left alone");
    CHECK(S::utf8Whole("\xC3\xA9\xC3", 3) == 2 && S::utf8Whole("\xE2\x82\xAC\xE2\x82", 5) == 3,
          "utf8Whole: only the last character is looked at");

    CHECK(S::hexValue('0') == 0 && S::hexValue('9') == 9 && S::hexValue('a') == 10 && S::hexValue('f') == 15 &&
          S::hexValue('A') == 10 && S::hexValue('F') == 15,
          "hexValue: the digits");
    CHECK(S::hexValue('g') < 0 && S::hexValue('G') < 0 && S::hexValue('/') < 0 && S::hexValue(':') < 0 &&
          S::hexValue('@') < 0 && S::hexValue('`') < 0 && S::hexValue('\0') < 0 && S::hexValue(' ') < 0,
          "hexValue: the neighbours of the digits");
}

static void testMalformed() {
    for (const char* doc : {"{", "[", "{\"a\"", "{\"a\":", "{\"a\":1", "{\"a\":1,", "[1,", "[1", "\"abc", "\"abc\\",
                            "\"\\u12", "[[]", "{\"a\":{}", "[\"a\",", "{\"a\":\"b\"", "[null", "[true,fal"}) {
        CHECK(fails(doc, Error::Incomplete), (std::string("cut short: ") + doc).c_str());
    }
    for (const char* doc : {"{\"a\"}", "{\"a\":}", "{\"a\":1,}", "[1,]", "[,1]", "[,]", "{,}", "{\"a\" 1}", "{a:1}",
                            "{'a':1}", "[1 2]", "[1}", "{\"a\":1]", "]", "}", ":", ",", "{\"a\":1 \"b\":2}",
                            "[1,,2]", "{\"a\"::1}", "{\"a\":1,,\"b\":2}", "[true false]", "{\"a\":1,2}", "{1:2}",
                            "[1:2]", "{\"a\":1;}", "[\"a\" \"b\"]", "{\"a\":[}", "[{]", "{[]}", "{\"a\":1,[]}",
                            "{null:1}", "[1,}", "{\"a\":1,]", "@", "\xEF\xBB\xBF{}", "\x80", "[=]"}) {
        CHECK(fails(doc, Error::Unexpected), (std::string("not JSON: ") + doc).c_str());
    }
    for (const char* doc : {"{}}", "{} {}", "{}{}", "[] x", "1 2", "\"a\" \"b\"", "null,", "[]]", "{} {", "{\"a\":1}x",
                            "true false", "[1],"}) {
        CHECK(fails(doc, Error::Trailing), (std::string("more than one document: ") + doc).c_str());
    }
    CHECK(fails(std::string("\"a\x01") + "b\"", Error::ControlChar), "a raw control character in a string");
    CHECK(fails("\"a\nb\"", Error::ControlChar), "a raw line end in a string");
    CHECK(fails("\"a\tb\"", Error::ControlChar), "a raw tab in a string");
    CHECK(fails("\"a\x1F\"", Error::ControlChar), "0x1F in a string");
    CHECK(fails(std::string("\"a\0b\"", 5), Error::ControlChar), "a NUL in a string");
    CHECK(fails(std::string("{\"a\0\":1}", 8), Error::ControlChar), "a NUL in a key");
    CHECK(fails(std::string("\0{}", 3), Error::Unexpected), "a NUL before the document");
    CHECK(fails(std::string("{}\0", 3), Error::Trailing), "a NUL after the document");
    CHECK(fails(std::string("[1,\0" "2]", 6), Error::Unexpected), "a NUL between tokens");
    CHECK(gives("\" \x7F\"", "=s: \x7F|"), "0x20 and 0x7F are ordinary characters");

    CHECK(scan("[1,]").offset == 3, "the offset points at the byte that was wrong");
    CHECK(scan("{\"a\":1}}").offset == 7, "also for trailing input");
    CHECK(scan("[1,").offset == 3, "and at the end of the input when it stopped short");
    CHECK(scan("[\"ab\\x\"]").offset == 5, "and inside a string");
    CHECK(scan("[1,2]").offset == 5 && scan("[1,2]").error == Error::None, "a good document has no error");
}

static void testStateAndReuse() {
    std::string values;
    char buffer[16];
    BambuJsonScan scan(KEYS, KEY_COUNT, buffer, sizeof(buffer), &record, &values);

    CHECK(!scan.done() && !scan.failed() && scan.depth() == 0, "a new scanner is neither done nor failed");
    CHECK(scan.feed("{", 1) && scan.depth() == 1 && scan.key(0) == BambuJsonScan::NO_KEY && !scan.isArray(0),
          "an object has no key before its first member");
    scan.reset();
    CHECK(scan.feed("{\"a\":[1,", 8) && !scan.done() && scan.depth() == 2, "part of a document is neither");
    CHECK(scan.isArray(1) && !scan.isArray(0) && scan.key(0) == 0 && scan.index(1) == 1,
          "the position can be read between feeds");
    CHECK(scan.feed("2]}", 3) && scan.done() && !scan.failed(), "done as soon as the last bracket closes");
    CHECK(scan.feed(" \n", 2) && scan.finish() && scan.finish(), "blanks after it are fine and finish() can repeat");
    CHECK(values == ".a[0]=n:1|.a[1]=n:2|", "the values of the document");
    CHECK(!scan.feed("x", 1) && scan.failed() && scan.error() == Error::Trailing && !scan.finish(),
          "anything else after the document fails it, also after finish()");

    values.clear();
    scan.reset();
    CHECK(!scan.failed() && scan.error() == Error::None && scan.errorOffset() == 0 && scan.depth() == 0,
          "reset() clears the failure");
    CHECK(!scan.feed("[1,}", 4) && scan.failed(), "a bad byte fails the document");
    CHECK(!scan.feed("2,3]", 4) && !scan.feed("", 0) && !scan.finish() && scan.error() == Error::Unexpected &&
          scan.errorOffset() == 3,
          "the failure stays: later input is ignored and the first error is kept");
    CHECK(values == "[0]=n:1|", "nothing is reported after the failure");

    values.clear();
    scan.reset();
    CHECK(scan.feed("{\"b\":\"ok\"}", 10) && scan.finish() && values == ".b=s:ok|", "the scanner works again after reset()");

    values.clear();
    scan.reset();
    scan.feed(nested(BambuJsonScan::MAX_DEPTH + 3, "").c_str(), BambuJsonScan::MAX_DEPTH + 5);
    scan.reset();
    CHECK(scan.feed("[1]", 3) && scan.finish() && values == "[0]=n:1|" && !scan.skipped(),
          "reset() in the middle of a skipped subtree, and it forgets the skip");

    values.clear();
    scan.reset();
    scan.feed("[\"\\uD83D", 8);
    scan.reset();
    CHECK(scan.feed("[\"a\\uDE00\"]", 11) && scan.finish() && values == "[0]=s:a?|", "reset() between the two halves of a pair");

    values.clear();
    scan.reset();
    scan.feed("[\"abcdefghijklmnopqrstuvwxyz", 28);
    scan.reset();
    CHECK(scan.feed("[\"ab\"]", 6) && scan.finish() && values == "[0]=s:ab|", "reset() in the middle of a long string");

    CHECK(scan.feed(nullptr, 0), "feeding nothing is allowed");
}

static void recordOpen(void* context, const BambuJsonScan& scan) {
    std::string& out = *static_cast<std::string*>(context);
    const size_t inner = scan.depth() - 1;
    for (size_t level = 0; level < inner; level++) {
        if (scan.isArray(level)) out += "[" + std::to_string(scan.index(level)) + "]";
        else out += scan.key(level) == BambuJsonScan::NO_KEY ? std::string(".?") : "." + std::string(KEYS[scan.key(level)]);
    }
    out += scan.isArray(inner) ? "[" : "{";
    if (scan.isArray(inner) ? scan.index(inner) != 0 : scan.key(inner) != BambuJsonScan::NO_KEY) callbackFaults++;
    out += "|";
}

static std::string opensOf(const std::string& doc, size_t chunk) {
    std::string out;
    char buffer[16];
    BambuJsonScan scan(KEYS, KEY_COUNT, buffer, sizeof(buffer), &record, &out);
    scan.setOpenFn(&recordOpen);
    for (size_t i = 0; i < doc.size(); i += chunk) scan.feed(doc.data() + i, doc.size() - i < chunk ? doc.size() - i : chunk);
    return scan.finish() ? out : "failed";
}

static void testOpenCallback() {
    const std::string doc = "{\"a\":[1,{\"b\":[],\"zz\":{}}],\"b\":{\"a\":2},\"a\":[[]]}";
    const std::string want = "{|.a[|.a[0]=n:1|.a[1]{|.a[1].b[|.a[1].?{|.b{|.b.a=n:2|.a[|.a[0][|";
    CHECK(opensOf(doc, doc.size()) == want, "every object and array is announced where it opens, values in between");
    CHECK(opensOf(doc, 1) == want && opensOf(doc, 5) == want, "the same in any chunking");
    CHECK(opensOf("[]", 2) == "[|" && opensOf("{}", 2) == "{|" && opensOf("7", 1) == "=n:7|", "empty containers are announced, a bare value has none");
    const size_t max = BambuJsonScan::MAX_DEPTH;
    std::string sixteen;
    for (size_t i = 0; i < max; i++) sixteen += zeroPath(i) + "[|";
    CHECK(opensOf(nested(max, ""), 100) == sixteen && opensOf(nested(max + 3, "{\"a\":[]}"), 100) == sixteen,
          "a container that is skipped is not announced");
    std::string out;
    BambuJsonScan scan(KEYS, KEY_COUNT, nullptr, 0, nullptr, &out);
    scan.setOpenFn(&recordOpen);
    scan.feed("[{}]", 4);
    scan.setOpenFn(nullptr);
    scan.reset();
    scan.feed("[{}]", 4);
    CHECK(scan.finish() && out == "[|[0]{|", "the open callback works without a value callback and can be taken away");
}

struct IndexProbe {
    size_t count = 0;
    uint16_t last = 0;
    uint16_t atMaxMinusOne = 0;
    uint16_t atMax = 0;
};

static void probeIndex(void* context, const BambuJsonScan& scan, const BambuJsonValue&) {
    IndexProbe& probe = *static_cast<IndexProbe*>(context);
    probe.last = scan.index(0);
    if (probe.count == BambuJsonScan::INDEX_MAX - 1u) probe.atMaxMinusOne = probe.last;
    if (probe.count == BambuJsonScan::INDEX_MAX) probe.atMax = probe.last;
    probe.count++;
}

static void testIndexLimit() {
    std::string doc = "[0";
    for (int i = 1; i < 70000; i++) doc += ",0";
    doc += "]";
    IndexProbe probe;
    char buffer[8];
    BambuJsonScan scan(nullptr, 0, buffer, sizeof(buffer), &probeIndex, &probe);
    scan.feed(doc.data(), doc.size());
    CHECK(scan.finish() && probe.count == 70000, "an array of 70000 elements scans");
    CHECK(probe.atMaxMinusOne == BambuJsonScan::INDEX_MAX - 1 && probe.atMax == BambuJsonScan::INDEX_MAX,
          "indexes count up to INDEX_MAX");
    CHECK(probe.last == BambuJsonScan::INDEX_MAX && BambuJsonScan::INDEX_MAX != BambuJsonScan::NO_INDEX,
          "and stay there, never becoming NO_INDEX");
}

// Strict JSON, written the plain recursive way, to say whether the scanner is
// right to accept or refuse a document. `depth` learns how deep it went.
struct Checker {
    const std::string& s;
    size_t at = 0;
    size_t depth = 0;
    size_t maxDepth = 0;

    void blanks() { while (at < s.size() && (s[at] == ' ' || s[at] == '\t' || s[at] == '\n' || s[at] == '\r')) at++; }
    bool eat(char c) { if (at < s.size() && s[at] == c) { at++; return true; } return false; }
    bool digits() { const size_t from = at; while (at < s.size() && s[at] >= '0' && s[at] <= '9') at++; return at > from; }

    bool string() {
        if (!eat('"')) return false;
        while (at < s.size()) {
            const unsigned char c = static_cast<unsigned char>(s[at++]);
            if (c == '"') return true;
            if (c < 0x20) return false;
            if (c != '\\') continue;
            if (at >= s.size()) return false;
            const char e = s[at++];
            if (e == 'u') {
                for (int i = 0; i < 4; i++) {
                    if (at >= s.size() || !isxdigit(static_cast<unsigned char>(s[at]))) return false;
                    at++;
                }
            } else if (!strchr("\"\\/bfnrt", e) || e == '\0') {
                return false;
            }
        }
        return false;
    }

    bool number() {
        eat('-');
        if (!eat('0') && !digits()) return false;
        if (eat('.') && !digits()) return false;
        if (eat('e') || eat('E')) {
            if (!eat('+')) eat('-');
            if (!digits()) return false;
        }
        return true;
    }

    bool word(const char* w) {
        const size_t n = strlen(w);
        if (s.compare(at, n, w) != 0) return false;
        at += n;
        return true;
    }

    bool container(char close) {
        const bool object = close == '}';
        at++;
        if (++depth > maxDepth) maxDepth = depth;
        blanks();
        if (eat(close)) { depth--; return true; }
        for (;;) {
            blanks();
            if (object && !(string() && (blanks(), eat(':')))) return false;
            if (!value()) return false;
            blanks();
            if (eat(close)) { depth--; return true; }
            if (!eat(',')) return false;
        }
    }

    bool value() {
        blanks();
        if (at >= s.size()) return false;
        switch (s[at]) {
            case '{': return container('}');
            case '[': return container(']');
            case '"': return string();
            case 't': return word("true");
            case 'f': return word("false");
            case 'n': return word("null");
            default:  return (s[at] == '-' || (s[at] >= '0' && s[at] <= '9')) && number();
        }
    }

    bool document() {
        if (!value()) return false;
        blanks();
        return at == s.size();
    }
};

static uint32_t rngState = 0x2545F491u;
static uint32_t rng() {
    rngState ^= rngState << 13;
    rngState ^= rngState >> 17;
    rngState ^= rngState << 5;
    return rngState;
}

static void testAgainstChecker() {
    static const char* const SEEDS[] = {
        "{\"a\":[1,2.5e-3,{\"b\":null,\"layer\":\"x\\ny\\u00e9\"}],\"b\":true,\"zz\":[[],{}],\"layer_num\":-0}",
        "[\"\\\"\",\"\\\\\",false,0,-1,1e9,[[[[\"deep\"]]]],{\"\":\"\"}]",
        "{\"print\":{\"command\":\"push_status\",\"layer_num\":13,\"ams\":{\"ams\":[{\"id\":\"0\",\"tray\":[{\"id\":\"3\"}]}]}}}",
        " [ 1 , \"two\" , { \"a\" : [ ] } ] ",
        "-12.50E+2",
    };
    static const char ALPHABET[] = "{}[]\",:\\ \n0123456789-+.eEtruefalsn/bu\x01\x7F\xC3\xA9xa";
    int disagreements = 0;
    int accepted = 0;
    int refused = 0;
    for (int round = 0; round < 60000; round++) {
        std::string doc = SEEDS[rng() % (sizeof(SEEDS) / sizeof(SEEDS[0]))];
        const int edits = static_cast<int>(rng() % 4);
        for (int e = 0; e < edits && !doc.empty(); e++) {
            const size_t at = rng() % doc.size();
            const char c = ALPHABET[rng() % (sizeof(ALPHABET) - 1)];
            switch (rng() % 3) {
                case 0:  doc[at] = c; break;
                case 1:  doc.insert(at, 1, c); break;
                default: doc.erase(at, 1); break;
            }
        }
        Checker checker{doc};
        const bool valid = checker.document();
        if (checker.maxDepth > BambuJsonScan::MAX_DEPTH) continue;
        const Result whole = scanChunked(doc, 0, 16);
        const Result bytes = scanChunked(doc, 1, 16);
        if (whole.ok != valid || !(whole == bytes)) {
            if (disagreements++ < 5) printf("  disagree (checker %d, scanner %d): %s\n", valid, whole.ok, doc.c_str());
        }
        if (valid) accepted++; else refused++;
    }
    printf("  checker: %d documents accepted, %d refused\n", accepted, refused);
    CHECK(accepted > 5000 && refused > 5000, "the generated documents cover both outcomes");
    CHECK(disagreements == 0, "the scanner accepts exactly the documents a strict checker accepts");
}

static void testRandomBytes() {
    int mismatches = 0;
    for (int round = 0; round < 20000; round++) {
        std::string doc;
        const size_t len = rng() % 48;
        for (size_t i = 0; i < len; i++) {
            doc += (rng() % 4 == 0) ? static_cast<char>(rng() & 0xFF) : "{}[]\",:\\ 01-.eutn"[rng() % 18];
        }
        if (!(scanChunked(doc, 0, 4) == scanChunked(doc, 1, 4))) mismatches++;
    }
    CHECK(mismatches == 0, "random bytes: the same result whole and byte by byte");
}

int main() {
    printf("=== Bambu JSON scanner tests ===\n");
    testTokenTypes();
    testPaths();
    testKeys();
    testEscapes();
    testNumbers();
    testLiterals();
    testEmptyAndWhitespace();
    testDepth();
    testTruncation();
    testMalformed();
    testStateAndReuse();
    testOpenCallback();
    testIndexLimit();
    testAgainstChecker();
    testRandomBytes();
    CHECK(chunkMismatches == 0, "chunk size never changed a result");
    CHECK(callbackFaults == 0, "every value was NUL-terminated at its length, with a consistent position");
    printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
