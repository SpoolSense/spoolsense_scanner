#ifndef BAMBU_MATCH_H
#define BAMBU_MATCH_H

#include <ctype.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>

// BambuMatch — does the spool SpoolSense linked to a tray agree with what the
// printer has set for that tray (issue #389)?
//
// Without Developer Mode the printer's tray type and colour are set by hand,
// so they drift: a new spool goes in and the slot still says what the last
// one was. The scanner knows the spool from its tag or from Spoolman and can
// point that out. Both checks only flag a clear difference: a false alarm on
// every spool would teach people to ignore the mark.

namespace BambuMatch {

enum class Verdict : uint8_t { Unknown, Same, Different };

// Below this CIE76 distance two colours count as the same. Measured pairs:
// a tag's red against the printer's red preset 23 to 38, sky against cyan
// blue 28, black against near black 5; red against orange 50, magenta
// against pink 54, black against white 95.
constexpr float COLOR_TOLERANCE = 40.0f;

namespace detail {

constexpr size_t TOKEN_MAX = 8;
constexpr size_t TEXT_MAX = 24;

struct Tokens {
    char text[TEXT_MAX];       // upper case, separators turned into NUL
    const char* parts[TOKEN_MAX];
    size_t count;
    char whole[TEXT_MAX];      // upper case, separators and spaces removed
};

inline bool separator(char c) {
    return c == '-' || c == '+' || c == ' ' || c == '/' || c == '_';
}

// "PET-G" is one base material, PETG, not a PET with a G added: the
// separator at `in` (index i) is dropped when it splits "PET" from a lone "G".
inline bool joinsBase(const Tokens& out, size_t t, const char* in, size_t i, bool inToken) {
    if (!inToken || out.count == 0) return false;
    const char* token = out.parts[out.count - 1];
    const size_t length = static_cast<size_t>(&out.text[t] - token);
    if (length != 3 || token[0] != 'P' || token[1] != 'E' || token[2] != 'T') return false;
    if (toupper(static_cast<unsigned char>(in[i + 1])) != 'G') return false;
    return in[i + 2] == '\0' || separator(in[i + 2]);
}

inline void split(const char* in, Tokens& out) {
    out.count = 0;
    size_t w = 0;
    size_t t = 0;
    bool inToken = false;
    for (size_t i = 0; in[i] != '\0' && t < TEXT_MAX - 1; i++) {
        const char c = static_cast<char>(toupper(static_cast<unsigned char>(in[i])));
        if (separator(c)) {
            if (joinsBase(out, t, in, i, inToken)) continue;
            out.text[t++] = '\0';
            inToken = false;
            continue;
        }
        if (w < TEXT_MAX - 1) out.whole[w++] = c;
        if (!inToken && out.count < TOKEN_MAX) out.parts[out.count++] = &out.text[t];
        inToken = true;
        out.text[t++] = c;
    }
    out.text[t] = '\0';
    out.whole[w] = '\0';
}

inline bool same(const char* a, const char* b) {
    size_t i = 0;
    while (a[i] != '\0' && a[i] == b[i]) i++;
    return a[i] == b[i];
}

// Same material name, ignoring a grade number at its end: "PA6", "PA12" and
// "PA" are one family. A part that is all digits ("95A" is not) stays whole.
inline bool sameFamily(const char* a, const char* b) {
    size_t la = 0;
    size_t lb = 0;
    while (a[la] != '\0') la++;
    while (b[lb] != '\0') lb++;
    size_t ea = la;
    size_t eb = lb;
    while (ea > 1 && isdigit(static_cast<unsigned char>(a[ea - 1]))) ea--;
    while (eb > 1 && isdigit(static_cast<unsigned char>(b[eb - 1]))) eb--;
    if (isdigit(static_cast<unsigned char>(a[0])) || isdigit(static_cast<unsigned char>(b[0]))) return same(a, b);
    if (ea != eb) return false;
    for (size_t i = 0; i < ea; i++) {
        if (a[i] != b[i]) return false;
    }
    return true;
}

inline bool contains(const Tokens& set, const char* part) {
    for (size_t i = 0; i < set.count; i++) {
        if (sameFamily(set.parts[i], part)) return true;
    }
    return false;
}

inline float toLinear(uint8_t channel) {
    const float c = static_cast<float>(channel) / 255.0f;
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

inline float labF(float t) {
    return t > 0.008856f ? cbrtf(t) : 7.787f * t + 16.0f / 116.0f;
}

inline void toLab(const uint8_t rgb[3], float& l, float& a, float& b) {
    const float r = toLinear(rgb[0]);
    const float g = toLinear(rgb[1]);
    const float bl = toLinear(rgb[2]);
    const float x = (0.4124f * r + 0.3576f * g + 0.1805f * bl) / 0.95047f;
    const float y = 0.2126f * r + 0.7152f * g + 0.0722f * bl;
    const float z = (0.0193f * r + 0.1192f * g + 0.9505f * bl) / 1.08883f;
    const float fx = labF(x);
    const float fy = labF(y);
    const float fz = labF(z);
    l = 116.0f * fy - 16.0f;
    a = 500.0f * (fx - fy);
    b = 200.0f * (fy - fz);
}

}  // namespace detail

// "PLA+" and "PLA", "PC-ABS" and "ABS", "PLA Silk" and "PLA", "PA6" and "PA" are the same:
// the printer's list has no entry for every blend and finish, so one name
// that is a whole part of the other counts. Case, spaces and separators do
// not matter ("PET-G" is "PETG", also next to a filler). Unknown when either
// side has no name.
inline Verdict material(const char* spool, const char* printer) {
    if (!spool || !printer) return Verdict::Unknown;
    detail::Tokens a;
    detail::Tokens b;
    detail::split(spool, a);
    detail::split(printer, b);
    if (a.whole[0] == '\0' || b.whole[0] == '\0') return Verdict::Unknown;
    if (detail::same(a.whole, b.whole)) return Verdict::Same;
    if (b.count == 1 && detail::contains(a, b.parts[0])) return Verdict::Same;
    if (a.count == 1 && detail::contains(b, a.parts[0])) return Verdict::Same;
    // Same parts in another order or with other separators: "PA6-CF" and "PA-CF".
    if (a.count == b.count) {
        bool all = true;
        for (size_t i = 0; i < a.count && all; i++) all = detail::contains(b, a.parts[i]);
        if (all) return Verdict::Same;
    }
    return Verdict::Different;
}

// CIE76 distance between two sRGB colours.
inline float colorDistance(const uint8_t a[3], const uint8_t b[3]) {
    float l1, a1, b1, l2, a2, b2;
    detail::toLab(a, l1, a1, b1);
    detail::toLab(b, l2, a2, b2);
    return sqrtf((l1 - l2) * (l1 - l2) + (a1 - a2) * (a1 - a2) + (b1 - b2) * (b1 - b2));
}

inline Verdict color(bool spoolKnown, const uint8_t spool[3], bool printerKnown, const uint8_t printer[3]) {
    if (!spoolKnown || !printerKnown) return Verdict::Unknown;
    return colorDistance(spool, printer) < COLOR_TOLERANCE ? Verdict::Same : Verdict::Different;
}

}  // namespace BambuMatch

#endif // BAMBU_MATCH_H
