#ifndef BAMBU_ZIP_H
#define BAMBU_ZIP_H

#include <cstddef>
#include <cstdint>
#include <cstring>

// BambuZip — reads the three zip structures needed to pull one entry out of a
// Bambu .gcode.3mf with HTTP range requests (issue #388):
//
//   1. findDirectory()     on the last bytes of the file: where the central
//                          directory is
//   2. findEntry()         on the central directory: the entry's method, sizes,
//                          CRC and where its local header is
//   3. localDataOffset()   on the local header: where the entry's bytes start,
//                          counted from that header
//   4. dataStart()         where the entry's bytes start in the file, after
//                          checking they end before the central directory
//
// Sizes and CRC are taken from the central directory only. Bambu's files set
// flag bit 3 (data descriptor), so the local header holds zeros for them. The
// name and extra field lengths are taken from the local header, because they
// may differ from the central directory's.
//
// The file comes from the network, so every field is checked against the
// buffer it sits in before it is used, and anything that does not add up is
// BadData. Zip64, archives split over disks, encrypted entries and methods
// other than stored and deflate are Unsupported.
//
// Pure logic: no heap, no Arduino. All numbers are little-endian.

struct BambuZipDirectory {
    uint32_t offset;  // of the central directory, from the start of the file
    uint32_t size;
    uint16_t entryCount;
};

struct BambuZipEntry {
    uint16_t method;
    uint16_t flags;
    uint32_t crc32;
    uint32_t compressedSize;
    uint32_t uncompressedSize;
    uint32_t localHeaderOffset;
};

namespace BambuZip {

enum class Result : uint8_t { Ok, NotFound, BadData, Unsupported };

constexpr uint16_t METHOD_STORED = 0;
constexpr uint16_t METHOD_DEFLATE = 8;
constexpr uint16_t FLAG_ENCRYPTED = 0x0001;
constexpr uint16_t FLAG_DATA_DESCRIPTOR = 0x0008;

constexpr size_t END_RECORD_SIZE = 22;
// The end record is followed by a comment of up to 65535 bytes, so a tail of
// this size always holds it.
constexpr size_t MAX_TAIL_SIZE = END_RECORD_SIZE + 65535;
constexpr size_t CENTRAL_HEADER_SIZE = 46;
constexpr size_t LOCAL_HEADER_SIZE = 30;

constexpr uint32_t END_SIGNATURE = 0x06054b50;
constexpr uint32_t CENTRAL_SIGNATURE = 0x02014b50;
constexpr uint32_t LOCAL_SIGNATURE = 0x04034b50;
constexpr uint32_t DIGITAL_SIGNATURE = 0x05054b50;
constexpr uint32_t ZIP64_LOCATOR_SIGNATURE = 0x07064b50;
constexpr size_t ZIP64_LOCATOR_SIZE = 20;
// Signature and a 16-bit size, then that many bytes.
constexpr size_t DIGITAL_SIGNATURE_HEADER_SIZE = 6;

// Zip64 puts all ones in a field whose real value is in an extra record.
constexpr uint16_t ZIP64_MARK16 = 0xFFFF;
constexpr uint32_t ZIP64_MARK32 = 0xFFFFFFFFu;

inline uint16_t le16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

inline uint32_t le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

// record points at 22 readable bytes; recordOffset is its place in the file.
inline Result readEndRecord(const uint8_t* record, uint32_t recordOffset, BambuZipDirectory* out) {
    const uint16_t disk = le16(record + 4);
    const uint16_t directoryDisk = le16(record + 6);
    const uint16_t entriesHere = le16(record + 8);
    const uint16_t entries = le16(record + 10);
    const uint32_t size = le32(record + 12);
    const uint32_t offset = le32(record + 16);

    if (entries == ZIP64_MARK16 || size == ZIP64_MARK32 || offset == ZIP64_MARK32) return Result::Unsupported;
    if (disk != 0 || directoryDisk != 0 || entriesHere != entries) return Result::Unsupported;
    // 64-bit sums: the two fields together can pass 4 GB.
    if (static_cast<uint64_t>(offset) + size > recordOffset) return Result::BadData;
    if (size < static_cast<uint64_t>(entries) * CENTRAL_HEADER_SIZE) return Result::BadData;

    out->offset = offset;
    out->size = size;
    out->entryCount = entries;
    return Result::Ok;
}

// tail holds the last tailLen bytes of a file of fileSize bytes. An end record
// is a signature whose comment ends exactly at the end of the file and whose
// central directory ends exactly where the record starts. A comment or an
// entry's bytes may hold the signature too, so both are required; bytes after
// the comment are not tolerated. The search runs backwards: of two places
// that qualify, the one nearer the end of the file is taken.
//
// NotFound means no place in this tail qualifies; a longer tail, up to
// MAX_TAIL_SIZE, may still hold the record. Once the tail covers the whole
// file, a place that looked like a record but did not qualify makes the
// result BadData, or Unsupported when it described a zip64 or split archive.
inline Result findDirectory(const uint8_t* tail, size_t tailLen, uint32_t fileSize,
                            BambuZipDirectory* out) {
    if (tailLen > fileSize) return Result::BadData;
    if (tailLen < END_RECORD_SIZE) return Result::NotFound;
    Result rejected = Result::NotFound;
    for (size_t at = tailLen - END_RECORD_SIZE + 1; at-- > 0;) {
        const uint8_t* record = tail + at;
        if (le32(record) != END_SIGNATURE) continue;
        const size_t after = tailLen - at - END_RECORD_SIZE;
        if (le16(record + 20) != after) continue;
        const uint32_t recordOffset = fileSize - static_cast<uint32_t>(tailLen - at);
        BambuZipDirectory candidate;
        const Result r = readEndRecord(record, recordOffset, &candidate);
        if (r == Result::Ok && static_cast<uint64_t>(candidate.offset) + candidate.size == recordOffset) {
            *out = candidate;
            return Result::Ok;
        }
        // A zip64 locator right before the record backs up its zip64 marks.
        if (r == Result::Unsupported && at >= ZIP64_LOCATOR_SIZE &&
            le32(record - ZIP64_LOCATOR_SIZE) == ZIP64_LOCATOR_SIGNATURE) {
            return Result::Unsupported;
        }
        if (r == Result::Unsupported) rejected = Result::Unsupported;
        else if (rejected == Result::NotFound) rejected = Result::BadData;
    }
    if (tailLen < fileSize && tailLen < MAX_TAIL_SIZE) return Result::NotFound;
    return rejected;
}

// header points at a whole central header that matched the name.
inline Result readEntry(const uint8_t* header, const BambuZipDirectory& where, BambuZipEntry* out) {
    BambuZipEntry entry;
    entry.flags = le16(header + 8);
    entry.method = le16(header + 10);
    entry.crc32 = le32(header + 16);
    entry.compressedSize = le32(header + 20);
    entry.uncompressedSize = le32(header + 24);
    entry.localHeaderOffset = le32(header + 42);
    const uint16_t disk = le16(header + 34);

    if (entry.flags & FLAG_ENCRYPTED) return Result::Unsupported;
    if (entry.method != METHOD_STORED && entry.method != METHOD_DEFLATE) return Result::Unsupported;
    if (entry.compressedSize == ZIP64_MARK32 || entry.uncompressedSize == ZIP64_MARK32 ||
        entry.localHeaderOffset == ZIP64_MARK32 || disk != 0) {
        return Result::Unsupported;
    }
    if (entry.method == METHOD_STORED && entry.compressedSize != entry.uncompressedSize) {
        return Result::BadData;
    }
    // The entry's header and bytes lie before the central directory.
    if (static_cast<uint64_t>(entry.localHeaderOffset) + LOCAL_HEADER_SIZE + entry.compressedSize >
        where.offset) {
        return Result::BadData;
    }
    *out = entry;
    return Result::Ok;
}

// What may follow the last file header of a central directory: nothing, or
// one digital signature record that fills the rest exactly. The record is
// part of the directory's size but is not an entry.
inline bool directoryEndsWith(const uint8_t* rest, size_t len) {
    if (len == 0) return true;
    if (len < DIGITAL_SIGNATURE_HEADER_SIZE || le32(rest) != DIGITAL_SIGNATURE) return false;
    return DIGITAL_SIGNATURE_HEADER_SIZE + le16(rest + 4) == len;
}

// directory holds the whole central directory that findDirectory() described.
// The name must match exactly and in full. Every header is walked, so a count
// or a length that does not fit the buffer is BadData even when the name was
// found before it, and so is a second entry with the same name.
inline Result findEntry(const uint8_t* directory, size_t len, const BambuZipDirectory& where,
                        const char* name, BambuZipEntry* out) {
    if (len != where.size) return Result::BadData;
    const size_t wanted = strlen(name);
    const uint8_t* match = nullptr;
    size_t at = 0;
    for (uint16_t i = 0; i < where.entryCount; i++) {
        if (len - at < CENTRAL_HEADER_SIZE) return Result::BadData;
        const uint8_t* header = directory + at;
        if (le32(header) != CENTRAL_SIGNATURE) return Result::BadData;
        const size_t nameLen = le16(header + 28);
        const size_t whole = CENTRAL_HEADER_SIZE + nameLen + le16(header + 30) + le16(header + 32);
        if (len - at < whole) return Result::BadData;
        if (nameLen == wanted && memcmp(header + CENTRAL_HEADER_SIZE, name, nameLen) == 0) {
            if (match) return Result::BadData;
            match = header;
        }
        at += whole;
    }
    if (!directoryEndsWith(directory + at, len - at)) return Result::BadData;
    if (!match) return Result::NotFound;
    return readEntry(match, where, out);
}

// header holds the first len bytes of the entry's local header; 30 are enough.
// dataOffset is where the entry's bytes start, counted from the local header.
inline Result localDataOffset(const uint8_t* header, size_t len, uint32_t* dataOffset) {
    if (len < LOCAL_HEADER_SIZE) return Result::BadData;
    if (le32(header) != LOCAL_SIGNATURE) return Result::BadData;
    *dataOffset = static_cast<uint32_t>(LOCAL_HEADER_SIZE + le16(header + 26) + le16(header + 28));
    return Result::Ok;
}

// dataOffset from localDataOffset(). The local name and extra lengths can
// differ from the central ones, so the end of the bytes is checked here, in
// 64 bits, against the start of the central directory.
inline Result dataStart(const BambuZipEntry& entry, const BambuZipDirectory& where, uint32_t dataOffset,
                        uint32_t* start) {
    const uint64_t begin = static_cast<uint64_t>(entry.localHeaderOffset) + dataOffset;
    if (begin + entry.compressedSize > where.offset) return Result::BadData;
    *start = static_cast<uint32_t>(begin);
    return Result::Ok;
}

}  // namespace BambuZip

#endif // BAMBU_ZIP_H
