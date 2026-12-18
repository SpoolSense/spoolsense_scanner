#ifndef BAMBU_DOWNLOAD_RULES_H
#define BAMBU_DOWNLOAD_RULES_H

#include <cstddef>
#include <cstdint>
#include <cstring>

// BambuDownloadRules — what the print file download accepts (issue #388).
//
// The link comes from the printer's report, and the answer's certificate is
// not checked yet. Until it is, only an https link to a named host is
// fetched: a link straight to an address, in any of the forms the network
// stack reads as one, is refused.
//
// Every 206 answer must carry a Content-Range that says it holds exactly the
// bytes that were asked for, and the file size is taken from that header
// only.
//
// Pure logic: no Arduino.

namespace BambuDownloadRules {

struct ContentRange {
    uint32_t first;
    uint32_t last;
    uint32_t total;
};

namespace detail {

inline bool isLetter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
inline bool isDigit(char c) { return c >= '0' && c <= '9'; }
inline bool endsHost(char c) { return c == '\0' || c == '/' || c == '?' || c == '#'; }

// Reads a decimal number that fits 32 bits. Leaves *p after its last digit.
inline bool readNumber(const char** p, uint32_t* out) {
    const char* s = *p;
    if (!isDigit(*s)) return false;
    uint64_t value = 0;
    while (isDigit(*s)) {
        value = value * 10 + static_cast<uint64_t>(*s - '0');
        if (value > UINT32_MAX) return false;
        s++;
    }
    *p = s;
    *out = static_cast<uint32_t>(value);
    return true;
}

}  // namespace detail

constexpr size_t HOST_MAX = 253;
constexpr size_t LABEL_MAX = 63;

// "https://" + host name + optional ":port" + optional path, which may carry
// a query. The name is dot-separated labels of letters, digits and inner
// hyphens, and the last label starts with a letter: no top-level domain
// starts with a digit, and every way of writing an IPv4 address does. User
// info and IPv6 literals are refused with everything else. HTTPClient takes
// the host up to the first '/' and sends the rest as it is, so a query right
// after the host, or a fragment anywhere, would fetch something else: both
// are refused.
inline bool fileUrlUsable(const char* url) {
    static const char SCHEME[] = "https://";
    if (url == nullptr || strncmp(url, SCHEME, sizeof(SCHEME) - 1) != 0) return false;
    const char* host = url + sizeof(SCHEME) - 1;
    const char* p = host;
    const char* label = host;
    while (!detail::endsHost(*p) && *p != ':') {
        const char c = *p;
        if (c == '.') {
            const size_t length = static_cast<size_t>(p - label);
            if (length == 0 || length > LABEL_MAX || label[0] == '-' || p[-1] == '-') return false;
            label = p + 1;
        } else if (!detail::isLetter(c) && !detail::isDigit(c) && c != '-') {
            return false;
        }
        p++;
    }
    const size_t hostLength = static_cast<size_t>(p - host);
    const size_t lastLength = static_cast<size_t>(p - label);
    if (hostLength == 0 || hostLength > HOST_MAX) return false;
    if (lastLength == 0 || lastLength > LABEL_MAX || !detail::isLetter(label[0]) || p[-1] == '-') return false;
    if (*p == ':') {
        p++;
        uint32_t port = 0;
        if (!detail::readNumber(&p, &port) || port == 0 || port > 65535) return false;
    }
    if (*p != '/' && *p != '\0') return false;
    return strchr(p, '#') == nullptr;
}

// "bytes first-last/total" with first <= last < total. A total of "*" is
// refused: the size is what the reader needs.
inline bool parseContentRange(const char* text, ContentRange* out) {
    static const char UNIT[] = "bytes ";
    if (text == nullptr || out == nullptr || strncmp(text, UNIT, sizeof(UNIT) - 1) != 0) return false;
    const char* p = text + sizeof(UNIT) - 1;
    ContentRange range = {};
    if (!detail::readNumber(&p, &range.first) || *p++ != '-') return false;
    if (!detail::readNumber(&p, &range.last) || *p++ != '/') return false;
    if (!detail::readNumber(&p, &range.total) || *p != '\0') return false;
    if (range.first > range.last || range.last >= range.total) return false;
    *out = range;
    return true;
}

// The answer to "bytes=first-last" holds exactly those bytes.
inline bool answersRange(const ContentRange& got, uint32_t first, uint32_t last, uint32_t bodyLength) {
    return got.first == first && got.last == last && bodyLength == last - first + 1;
}

// The answer to "bytes=-maxLength" is the whole suffix: the last maxLength
// bytes, or the whole file when it is shorter, as long as the body with it.
inline bool answersTail(const ContentRange& got, uint32_t maxLength, uint32_t bodyLength) {
    const uint32_t want = got.total < maxLength ? got.total : maxLength;
    return got.last == got.total - 1 && bodyLength == got.last - got.first + 1 && bodyLength == want;
}

}  // namespace BambuDownloadRules

#endif // BAMBU_DOWNLOAD_RULES_H
