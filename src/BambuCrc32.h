#ifndef BAMBU_CRC32_H
#define BAMBU_CRC32_H

#include <cstddef>
#include <cstdint>

// BambuCrc32 — the CRC-32 a zip stores for each entry (issue #388): IEEE
// 802.3 polynomial, reflected, start value and final xor 0xFFFFFFFF.
//
// The bytes can arrive in pieces of any size, so the unzipped gcode is checked
// while it streams past. Pure logic: no heap, no Arduino.

struct BambuCrc32Table {
    uint32_t entry[256];

    constexpr BambuCrc32Table() : entry() {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int bit = 0; bit < 8; bit++) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            entry[i] = c;
        }
    }
};

inline constexpr BambuCrc32Table BAMBU_CRC32_TABLE{};

class BambuCrc32 {
public:
    void reset() { state_ = START; }

    void update(const uint8_t* data, size_t len) {
        uint32_t c = state_;
        for (size_t i = 0; i < len; i++) c = BAMBU_CRC32_TABLE.entry[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
        state_ = c;
    }

    uint32_t value() const { return state_ ^ START; }

private:
    static constexpr uint32_t START = 0xFFFFFFFFu;

    uint32_t state_ = START;
};

#endif // BAMBU_CRC32_H
