#ifndef BAMBU_LINK_STORE_H
#define BAMBU_LINK_STORE_H

#include "BambuTrayLinks.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

// BambuLinkStore — the tray links as they are kept in NVS, with the serial
// of the printer whose trays they name (issue #389).
//
// A tray number means nothing on another printer, so links saved for one
// printer are dropped when the scanner is set up for another one.
//
// Stored form:
//   byte 0      VERSION (2)
//   byte 1      length of the printer serial, 1 to SERIAL_MAX
//   then        the serial, without a NUL
//   then        the links as BambuTrayLinks::save() writes them
// The form before this one was the BambuTrayLinks blob alone (its first byte
// is BambuTrayLinks::BLOB_VERSION, 1): it names no printer, so its links are
// dropped as well. They belong to a build that was never released.
//
// Pure logic: no heap, no Arduino.

namespace BambuLinkStore {

constexpr uint8_t VERSION = 2;
constexpr size_t SERIAL_MAX = 31;
constexpr size_t HEADER_SIZE = 2;
constexpr size_t MAX_BLOB_SIZE = HEADER_SIZE + SERIAL_MAX + BambuTrayLinks::MAX_BLOB_SIZE;

static_assert(VERSION != BambuTrayLinks::BLOB_VERSION, "the old form must be told apart");

enum class Loaded : uint8_t {
    Links,         // the links of this printer
    OtherPrinter,  // saved for another printer: dropped
    NoPrinter,     // the old form, which names no printer: dropped
    Unreadable,    // not a blob save() could have written: dropped
};

// Returns the bytes written, or 0 when the buffer is too small or the serial
// is empty or longer than SERIAL_MAX.
inline size_t save(const BambuTrayLinks& links, const char* serial, uint8_t* out, size_t capacity) {
    const size_t length = serial ? strlen(serial) : 0;
    if (length == 0 || length > SERIAL_MAX || !out || capacity < HEADER_SIZE + length) return 0;
    out[0] = VERSION;
    out[1] = static_cast<uint8_t>(length);
    memcpy(out + HEADER_SIZE, serial, length);
    const size_t written = links.save(out + HEADER_SIZE + length, capacity - HEADER_SIZE - length);
    return written == 0 ? 0 : HEADER_SIZE + length + written;
}

// Fills `links` only for Loaded::Links; otherwise they are left empty.
inline Loaded load(const uint8_t* blob, size_t size, const char* serial, BambuTrayLinks* links) {
    links->load(nullptr, 0);
    if (!blob || size == 0) return Loaded::Unreadable;
    if (blob[0] == BambuTrayLinks::BLOB_VERSION) return Loaded::NoPrinter;
    if (blob[0] != VERSION || size < HEADER_SIZE) return Loaded::Unreadable;
    const size_t length = blob[1];
    if (length == 0 || length > SERIAL_MAX || size < HEADER_SIZE + length) return Loaded::Unreadable;
    const size_t mine = serial ? strlen(serial) : 0;
    if (mine != length || memcmp(blob + HEADER_SIZE, serial, length) != 0) return Loaded::OtherPrinter;
    return links->load(blob + HEADER_SIZE + length, size - HEADER_SIZE - length) ? Loaded::Links : Loaded::Unreadable;
}

}  // namespace BambuLinkStore

#endif // BAMBU_LINK_STORE_H
