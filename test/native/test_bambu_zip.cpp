// Zip directory parser tests — #388. The small archives come from
// gen_bambu_zip_vectors.py; the values expected for each entry are what
// Python's zipfile reads from the same bytes. Damaged archives are made here
// by changing single fields.
//
// SPOOLSENSE_BAMBU_3MF=<path to a .gcode.3mf> also unpacks a real job the way
// the firmware will and prints its totals. SPOOLSENSE_BAMBU_ENTRY picks the
// entry; the default is Metadata/plate_1.gcode.
#include "BambuCrc32.h"
#include "BambuGcodeUsage.h"
#include "BambuInflate.h"
#include "BambuZip.h"
#include "bambu_zip_vectors.h"
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

using BambuZip::Result;
using Bytes = std::vector<uint8_t>;

static const size_t VECTOR_COUNT = sizeof(BAMBU_ZIP_VECTORS) / sizeof(BAMBU_ZIP_VECTORS[0]);
static const char* GCODE_NAME = "Metadata/plate_1.gcode";

static BambuInflate inflater;
static uint8_t window[BambuInflate::WINDOW_SIZE];

static void put16(Bytes& b, size_t at, uint16_t v) {
    b[at] = static_cast<uint8_t>(v);
    b[at + 1] = static_cast<uint8_t>(v >> 8);
}

static void put32(Bytes& b, size_t at, uint32_t v) {
    put16(b, at, static_cast<uint16_t>(v));
    put16(b, at + 2, static_cast<uint16_t>(v >> 16));
}

static Bytes fileOf(const BambuZipVector& v) { return Bytes(v.file, v.file + v.fileLen); }

static Bytes directoryOf(const BambuZipVector& v) {
    return Bytes(v.file + v.directoryOffset, v.file + v.directoryOffset + v.directorySize);
}

static BambuZipDirectory whereOf(const BambuZipVector& v) {
    return {v.directoryOffset, v.directorySize, v.entryCount};
}

static size_t endRecordAt(const BambuZipVector& v) {
    return v.fileLen - BambuZip::END_RECORD_SIZE - v.commentLen;
}

// Place of an entry's central header in the directory, found the slow way.
static size_t centralHeaderAt(const Bytes& directory, const char* name) {
    size_t at = 0;
    while (at + 46 <= directory.size()) {
        const size_t nameLen = directory[at + 28] | (directory[at + 29] << 8);
        const size_t extraLen = directory[at + 30] | (directory[at + 31] << 8);
        const size_t commentLen = directory[at + 32] | (directory[at + 33] << 8);
        if (std::string(directory.begin() + at + 46, directory.begin() + at + 46 + nameLen) == name) return at;
        at += 46 + nameLen + extraLen + commentLen;
    }
    printf("  FAIL no entry named %s\n", name);
    failures++;
    return 0;
}

struct MemorySource {
    const uint8_t* data;
    size_t left;
};

static int readMemory(void* ctx) {
    MemorySource* s = static_cast<MemorySource*>(ctx);
    if (s->left == 0) return -1;
    s->left--;
    return *s->data++;
}

static bool appendBytes(void* ctx, const uint8_t* data, size_t len) {
    Bytes* out = static_cast<Bytes*>(ctx);
    out->insert(out->end(), data, data + len);
    return true;
}

// The firmware's order of work, on a file in memory: the tail, the directory,
// the local header, then the entry's bytes. False when any step fails or the
// unpacked bytes do not match the directory's size and CRC.
static bool extract(const Bytes& file, const char* name, size_t tailLen, Bytes* out, BambuZipEntry* entryOut) {
    tailLen = std::min(tailLen, file.size());
    BambuZipDirectory where;
    if (BambuZip::findDirectory(file.data() + file.size() - tailLen, tailLen,
                                static_cast<uint32_t>(file.size()), &where) != Result::Ok) return false;
    BambuZipEntry entry;
    if (BambuZip::findEntry(file.data() + where.offset, where.size, where, name, &entry) != Result::Ok) return false;
    uint32_t dataOffset = 0;
    const uint8_t* local = file.data() + entry.localHeaderOffset;
    if (BambuZip::localDataOffset(local, BambuZip::LOCAL_HEADER_SIZE, &dataOffset) != Result::Ok) return false;
    uint32_t dataAt = 0;
    if (BambuZip::dataStart(entry, where, dataOffset, &dataAt) != Result::Ok) return false;

    out->clear();
    if (entry.method == BambuZip::METHOD_STORED) {
        out->assign(file.data() + dataAt, file.data() + dataAt + entry.compressedSize);
    } else {
        MemorySource source{file.data() + dataAt, entry.compressedSize};
        if (inflater.run(window, readMemory, &source, appendBytes, out) != BambuInflate::Result::Ok) return false;
        if (inflater.bytesIn() != entry.compressedSize) return false;
    }
    BambuCrc32 crc;
    crc.update(out->data(), out->size());
    *entryOut = entry;
    return out->size() == entry.uncompressedSize && crc.value() == entry.crc32;
}

static void testVectors() {
    for (size_t i = 0; i < VECTOR_COUNT; i++) {
        const BambuZipVector& v = BAMBU_ZIP_VECTORS[i];
        const std::string label = std::string(v.label) + ": ";
        const Bytes file = fileOf(v);
        const size_t shortest = BambuZip::END_RECORD_SIZE + v.commentLen;

        BambuZipDirectory whole = {}, tail = {}, none = {};
        const Result wholeResult = BambuZip::findDirectory(file.data(), file.size(), static_cast<uint32_t>(file.size()), &whole);
        const Result tailResult = BambuZip::findDirectory(file.data() + file.size() - shortest, shortest,
                                                          static_cast<uint32_t>(file.size()), &tail);
        CHECK(wholeResult == Result::Ok && whole.offset == v.directoryOffset && whole.size == v.directorySize &&
              whole.entryCount == v.entryCount, (label + "directory found in the whole file").c_str());
        CHECK(tailResult == Result::Ok && tail.offset == v.directoryOffset && tail.size == v.directorySize &&
              tail.entryCount == v.entryCount, (label + "directory found in a tail that just holds the end record").c_str());
        CHECK(BambuZip::findDirectory(file.data() + file.size() - shortest + 1, shortest - 1,
                                      static_cast<uint32_t>(file.size()), &none) == Result::NotFound,
              (label + "a tail one byte too short has no end record").c_str());

        const Bytes directory = directoryOf(v);
        bool fieldsOk = true, dataOk = true;
        for (size_t e = 0; e < v.entryCount; e++) {
            const BambuZipVectorEntry& want = v.entries[e];
            BambuZipEntry got = {};
            if (BambuZip::findEntry(directory.data(), directory.size(), whole, want.name, &got) != Result::Ok ||
                got.method != want.method || got.flags != want.flags || got.crc32 != want.crc ||
                got.compressedSize != want.compressedSize || got.uncompressedSize != want.uncompressedSize ||
                got.localHeaderOffset != want.localHeaderOffset) {
                printf("  fields of %s\n", want.name);
                fieldsOk = false;
            }
            uint32_t dataOffset = 0;
            Bytes bytes;
            BambuZipEntry entry = {};
            const Bytes plain = want.plain ? Bytes(want.plain, want.plain + want.uncompressedSize) : Bytes();
            if (BambuZip::localDataOffset(file.data() + want.localHeaderOffset, 30, &dataOffset) != Result::Ok ||
                dataOffset != want.dataOffset || !extract(file, want.name, shortest, &bytes, &entry) || bytes != plain) {
                printf("  data of %s\n", want.name);
                dataOk = false;
            }
        }
        CHECK(fieldsOk, (label + "every entry is found by name with the directory's values").c_str());
        CHECK(dataOk, (label + "every entry's bytes are found, unpack and match their CRC").c_str());
    }
}

static void testEndRecord() {
    const BambuZipVector& v = BAMBU_ZIP_VECTORS[0];
    const uint32_t size = static_cast<uint32_t>(v.fileLen);
    const size_t at = endRecordAt(v);
    BambuZipDirectory where = {};
    Bytes file = fileOf(v);
    CHECK(v.commentLen > 0, "set-up: the first archive has a comment");

    CHECK(BambuZip::findDirectory(file.data(), file.size(), size - 1, &where) == Result::BadData &&
          BambuZip::findDirectory(file.data(), file.size(), 10, &where) == Result::BadData,
          "a tail longer than the file is refused");
    CHECK(BambuZip::findDirectory(file.data() + file.size() - 21, 21, size, &where) == Result::NotFound &&
          BambuZip::findDirectory(file.data(), 0, size, &where) == Result::NotFound,
          "a tail shorter than an end record holds none");

    file[at] ^= 0x01;
    CHECK(BambuZip::findDirectory(file.data(), file.size(), size, &where) == Result::NotFound,
          "a wrong end signature is not an end record");

    file = fileOf(v);
    put16(file, at + 20, static_cast<uint16_t>(v.commentLen + 1));
    CHECK(BambuZip::findDirectory(file.data(), file.size(), size, &where) == Result::NotFound,
          "a comment length that runs past the file is not an end record");
    put16(file, at + 20, static_cast<uint16_t>(v.commentLen - 1));
    CHECK(BambuZip::findDirectory(file.data(), file.size(), size, &where) == Result::NotFound,
          "a record with a byte left after its comment is not an end record");

    struct Patch { size_t field; int width; uint32_t value; Result want; const char* msg; };
    const Patch patches[] = {
        {4, 2, 1, Result::Unsupported, "an archive that is not on disk 0 is unsupported"},
        {6, 2, 1, Result::Unsupported, "a directory on another disk is unsupported"},
        {8, 2, v.entryCount - 1u, Result::Unsupported, "entries spread over disks are unsupported"},
        {10, 2, 0xFFFF, Result::Unsupported, "zip64 mark in the entry count"},
        {12, 4, 0xFFFFFFFFu, Result::Unsupported, "zip64 mark in the directory size"},
        {16, 4, 0xFFFFFFFFu, Result::Unsupported, "zip64 mark in the directory offset"},
        {16, 4, v.directoryOffset + 1, Result::BadData, "a directory that runs into the end record is refused"},
        {16, 4, v.directoryOffset - 1, Result::BadData, "a directory that ends before the end record is refused"},
        {16, 4, 0xFFFFFF00u, Result::BadData, "offset plus size past 4 GB does not wrap into range"},
        {12, 4, v.entryCount * 46u - 1, Result::BadData, "a directory too small for its entry count is refused"},
    };
    for (const Patch& p : patches) {
        file = fileOf(v);
        if (p.width == 2) put16(file, at + p.field, static_cast<uint16_t>(p.value));
        else put32(file, at + p.field, p.value);
        CHECK(BambuZip::findDirectory(file.data(), file.size(), size, &where) == p.want, p.msg);
    }

    file = fileOf(v);
    put16(file, at + 8, 0xFFFF);
    put16(file, at + 10, 0xFFFF);
    CHECK(BambuZip::findDirectory(file.data(), file.size(), size, &where) == Result::Unsupported,
          "zip64 mark in both entry counts");

    // An end signature one byte too far back to be followed by a whole record.
    Bytes shortTail(22, 0);
    put32(shortTail, 1, BambuZip::END_SIGNATURE);
    CHECK(BambuZip::findDirectory(shortTail.data(), shortTail.size(), 22, &where) == Result::NotFound,
          "an end signature with 21 bytes left is not an end record");

    file = fileOf(v);
    put16(file, at + 8, 0);
    put16(file, at + 10, 0);
    put32(file, at + 12, 0);
    put32(file, at + 16, static_cast<uint32_t>(at));
    CHECK(BambuZip::findDirectory(file.data(), file.size(), size, &where) == Result::Ok &&
          where.entryCount == 0 && where.size == 0, "an archive with no entries is read");

    BambuZipEntry entry = {};
    CHECK(BambuZip::findEntry(file.data(), 0, where, GCODE_NAME, &entry) == Result::NotFound,
          "nothing is found in an empty directory");
    // Smallest size for the count, moved so it still ends at the record.
    file = fileOf(v);
    put32(file, at + 12, v.entryCount * 46u);
    put32(file, at + 16, static_cast<uint32_t>(at - v.entryCount * 46u));
    CHECK(BambuZip::findDirectory(file.data(), file.size(), size, &where) == Result::Ok &&
          where.size == v.entryCount * 46u, "a directory just large enough for its entry count is accepted");
}

static bool findsRealDirectory(const Bytes& file, const BambuZipVector& v) {
    BambuZipDirectory where = {};
    return BambuZip::findDirectory(file.data(), file.size(), static_cast<uint32_t>(file.size()), &where) == Result::Ok &&
           where.offset == v.directoryOffset && where.size == v.directorySize && where.entryCount == v.entryCount;
}

// The end signature can also turn up in the archive comment or in an entry's
// bytes. Only a place whose comment ends the file is the record, and of two
// such places the one nearer the end.
static void testEndRecordChoice() {
    const BambuZipVector& v = BAMBU_ZIP_VECTORS[0];
    const size_t commentAt = endRecordAt(v) + BambuZip::END_RECORD_SIZE;
    const BambuZipVectorEntry& first = v.entries[0];
    const size_t payloadAt = first.localHeaderOffset + first.dataOffset;
    CHECK(v.commentLen > BambuZip::END_RECORD_SIZE && first.method == BambuZip::METHOD_STORED &&
          first.uncompressedSize >= BambuZip::END_RECORD_SIZE,
          "set-up: the comment and the first entry's stored bytes can each hold an end record");

    Bytes file = fileOf(v);
    put32(file, commentAt, BambuZip::END_SIGNATURE);
    std::fill(file.begin() + commentAt + 4, file.end(), 0xFF);
    CHECK(findsRealDirectory(file, v), "an end signature in the comment whose own comment would not fit is passed over");

    // A whole record of zeros in the comment, then one more comment byte: it
    // would give an empty directory at offset 0.
    file = fileOf(v);
    put32(file, commentAt, BambuZip::END_SIGNATURE);
    std::fill(file.begin() + commentAt + 4, file.begin() + commentAt + BambuZip::END_RECORD_SIZE, 0);
    CHECK(findsRealDirectory(file, v), "a record in the comment that stops short of the end of the file is passed over");

    file = fileOf(v);
    put32(file, payloadAt, BambuZip::END_SIGNATURE);
    std::fill(file.begin() + payloadAt + 4, file.begin() + payloadAt + BambuZip::END_RECORD_SIZE, 0);
    CHECK(findsRealDirectory(file, v), "a record in an entry's bytes that stops short of the end of the file is passed over");

    put16(file, payloadAt + 20, static_cast<uint16_t>(file.size() - payloadAt - BambuZip::END_RECORD_SIZE));
    // An empty directory at the record's own place: this one qualifies too.
    put32(file, payloadAt + 16, static_cast<uint32_t>(payloadAt));
    Bytes alone = file;
    put32(alone, endRecordAt(v), 0);
    BambuZipDirectory early = {};
    CHECK(BambuZip::findDirectory(alone.data(), alone.size(), static_cast<uint32_t>(alone.size()), &early) ==
                  Result::Ok &&
              early.offset == payloadAt && early.size == 0,
          "set-up: the record in the entry's bytes qualifies on its own");
    CHECK(findsRealDirectory(file, v), "of two records that end the file, the one nearer the end is taken");
    // A whole record at the very end of the comment, with an empty comment of
    // its own: it ends the file, but its directory does not end at it.
    file = fileOf(v);
    const size_t fakeAt = file.size() - BambuZip::END_RECORD_SIZE;
    put32(file, fakeAt, BambuZip::END_SIGNATURE);
    std::fill(file.begin() + fakeAt + 4, file.end(), 0);
    CHECK(findsRealDirectory(file, v), "a record in the comment that ends the file but not its directory is passed over");
    BambuZipDirectory where = {};
    const size_t tail = file.size() - endRecordAt(v) - 1;
    CHECK(BambuZip::findDirectory(file.data() + file.size() - tail, tail, static_cast<uint32_t>(file.size()), &where) ==
              Result::NotFound,
          "with only the comment's record in the tail, a longer tail is asked for");
}

static void testNames() {
    const BambuZipVector& v = BAMBU_ZIP_VECTORS[0];
    const Bytes directory = directoryOf(v);
    const BambuZipDirectory where = whereOf(v);
    BambuZipEntry a = {}, b = {}, c = {}, none = {};

    CHECK(BambuZip::findEntry(directory.data(), directory.size(), where, "Metadata/plate_1", &a) == Result::Ok &&
          BambuZip::findEntry(directory.data(), directory.size(), where, GCODE_NAME, &b) == Result::Ok &&
          BambuZip::findEntry(directory.data(), directory.size(), where, "Metadata/plate_1.gcode.md5", &c) == Result::Ok &&
          a.crc32 != b.crc32 && b.crc32 != c.crc32 && a.crc32 != c.crc32,
          "a name that is the start of another name finds its own entry");

    const char* absent[] = {"Metadata/plate_2.gcode", "Metadata/plate_1.gcod", "Metadata/plate_1.gcode ",
                            "metadata/plate_1.gcode", "plate_1.gcode", ""};
    bool ok = true;
    for (const char* name : absent) {
        if (BambuZip::findEntry(directory.data(), directory.size(), where, name, &none) != Result::NotFound) ok = false;
    }
    CHECK(ok, "shorter, longer, differently cased and empty names are not found");
}

static Result lookUp(const Bytes& directory, const BambuZipDirectory& where, const char* name = GCODE_NAME) {
    BambuZipEntry entry = {};
    return BambuZip::findEntry(directory.data(), directory.size(), where, name, &entry);
}

static void testDamagedDirectory() {
    const BambuZipVector& v = BAMBU_ZIP_VECTORS[0];
    const Bytes clean = directoryOf(v);
    BambuZipDirectory where = whereOf(v);
    const size_t first = 0;
    const size_t last = centralHeaderAt(clean, v.entries[v.entryCount - 1].name);
    CHECK(strcmp(v.entries[0].name, GCODE_NAME) != 0 && strcmp(v.entries[v.entryCount - 1].name, GCODE_NAME) != 0,
          "set-up: the gcode is neither the first nor the last entry");

    // Each cut buffer is a fresh copy of exactly that size, so a read past
    // its end is outside the allocation.
    where.size++;
    CHECK(lookUp(clean, where) == Result::BadData, "a buffer that is not as long as the end record said is refused");
    where.size = static_cast<uint32_t>(clean.size() - 1);
    CHECK(lookUp(Bytes(clean.begin(), clean.end() - 1), where) == Result::BadData, "a last header cut short is refused");
    where.size = static_cast<uint32_t>(last + 45);
    CHECK(lookUp(Bytes(clean.begin(), clean.begin() + last + 45), where) == Result::BadData,
          "a directory that ends inside a header's fixed part is refused");
    where.size = static_cast<uint32_t>(last);
    CHECK(lookUp(Bytes(clean.begin(), clean.begin() + last), where) == Result::BadData,
          "a directory that ends before its last header is refused");

    where = whereOf(v);
    Bytes directory = clean;
    directory[first + 1] ^= 0x20;
    CHECK(lookUp(directory, where) == Result::BadData, "a wrong signature before the entry is refused");
    directory = clean;
    directory[last + 3] ^= 0x01;
    CHECK(lookUp(directory, where) == Result::BadData, "a wrong signature after the entry is refused");

    where.entryCount = v.entryCount + 1;
    CHECK(lookUp(clean, where) == Result::BadData, "an entry count one too high is refused");
    where.entryCount = v.entryCount - 1;
    CHECK(lookUp(clean, where) == Result::BadData, "an entry count one too low is refused, though the name is there");
    CHECK(lookUp(clean, where, v.entries[v.entryCount - 1].name) == Result::BadData,
          "an entry the count leaves out is not reported as missing");

    where = whereOf(v);
    directory = clean;
    put16(directory, last + 28, 0xFFFF);
    CHECK(lookUp(directory, where) == Result::BadData, "a name length that runs past the directory is refused");
    directory = clean;
    put16(directory, last + 32, 1);
    CHECK(lookUp(directory, where) == Result::BadData, "an entry comment that runs past the directory is refused");
    directory = clean;
    put16(directory, first + 32, static_cast<uint16_t>(clean.size() - centralHeaderAt(clean, v.entries[1].name) + 4));
    CHECK(lookUp(directory, where) == Result::BadData,
          "a header that claims the rest of the directory and more is refused, with entries still to come");

    // The first entry is "<gcode name>.md5". Moving its last four name bytes
    // into the extra field leaves two entries with the gcode's name.
    CHECK(std::string(v.entries[0].name) == std::string(GCODE_NAME) + ".md5",
          "set-up: the first entry's name is the gcode name plus four characters");
    directory = clean;
    put16(directory, first + 28, static_cast<uint16_t>(strlen(GCODE_NAME)));
    put16(directory, first + 30, 4);
    CHECK(lookUp(directory, where) == Result::BadData, "two entries with the wanted name are refused");
}

static Bytes joined(const Bytes& a, const Bytes& b) {
    Bytes out(a.size() + b.size());
    std::copy(a.begin(), a.end(), out.begin());
    std::copy(b.begin(), b.end(), out.begin() + a.size());
    return out;
}

// A central directory may end with a digital signature record: signature
// 0x05054b50, a 16-bit size, that many bytes. It counts in the directory's
// size but is not an entry.
static void testSignatureRecord() {
    const BambuZipVector& v = BAMBU_ZIP_VECTORS[0];
    const Bytes clean = directoryOf(v);
    BambuZipDirectory where = whereOf(v);
    BambuZipEntry plain = {};
    BambuZip::findEntry(clean.data(), clean.size(), where, GCODE_NAME, &plain);

    Bytes large = {0x50, 0x4b, 0x05, 0x05, 0x00, 0x01};
    large.resize(6 + 256, 0x58);
    struct Case { Bytes record; Result want; const char* msg; };
    const Case cases[] = {
        {{0x50, 0x4b, 0x05, 0x05, 0x01, 0x00, 0x58}, Result::Ok, "a digital signature record after the file headers is accepted"},
        {{0x50, 0x4b, 0x05, 0x05, 0x00, 0x00}, Result::Ok, "a digital signature record with no data is accepted"},
        {large, Result::Ok, "the record's size is a 16-bit little-endian field"},
        {{0x50, 0x4b, 0x05, 0x04, 0x01, 0x00, 0x58}, Result::BadData, "other bytes after the file headers are refused"},
        {{0x50, 0x4b, 0x05, 0x05, 0x02, 0x00, 0x58}, Result::BadData, "a digital signature record that runs past the directory is refused"},
        {{0x50, 0x4b, 0x05, 0x05, 0x00, 0x00, 0x58}, Result::BadData, "a byte after the digital signature record is refused"},
        {{0x50, 0x4b, 0x05, 0x05, 0x01}, Result::BadData, "a digital signature record cut inside its size is refused"},
        {{0x50, 0x4b, 0x05}, Result::BadData, "a digital signature record cut inside its signature is refused"},
        {{0x00}, Result::BadData, "a single byte after the file headers is refused"},
    };
    for (const Case& c : cases) {
        // An allocation of exactly the directory's size, so a read past it is caught.
        const Bytes directory = joined(clean, c.record);
        where.size = static_cast<uint32_t>(directory.size());
        BambuZipEntry got = {};
        const Result result = BambuZip::findEntry(directory.data(), directory.size(), where, GCODE_NAME, &got);
        CHECK(result == c.want && (result != Result::Ok || (got.crc32 == plain.crc32 &&
              got.localHeaderOffset == plain.localHeaderOffset && got.compressedSize == plain.compressedSize)), c.msg);
    }

    const Bytes directory = joined(clean, cases[0].record);
    where.size = static_cast<uint32_t>(directory.size());
    CHECK(lookUp(directory, where, "Metadata/plate_2.gcode") == Result::NotFound,
          "a name that is not there is still just not found");
    where.entryCount++;
    CHECK(lookUp(directory, where) == Result::BadData, "the digital signature record is not an entry");

    // The whole way through a file: the record sits between the last file
    // header and the end record, and the end record's size covers it.
    Bytes file = fileOf(v);
    const size_t at = endRecordAt(v);
    file.insert(file.begin() + at, cases[0].record.begin(), cases[0].record.end());
    put32(file, at + cases[0].record.size() + 12, static_cast<uint32_t>(v.directorySize + cases[0].record.size()));
    Bytes bytes;
    BambuZipEntry entry = {};
    CHECK(extract(file, GCODE_NAME, file.size(), &bytes, &entry) && bytes.size() == plain.uncompressedSize &&
          entry.crc32 == plain.crc32, "an entry is unpacked from an archive whose directory ends with the record");
}

static void testEntryRules() {
    const BambuZipVector& v = BAMBU_ZIP_VECTORS[0];
    const Bytes clean = directoryOf(v);
    const BambuZipDirectory where = whereOf(v);
    const size_t at = centralHeaderAt(clean, GCODE_NAME);
    const size_t otherAt = centralHeaderAt(clean, "Metadata/plate_1");
    const BambuZipVectorEntry* gcode = nullptr;
    for (size_t e = 0; e < v.entryCount; e++) {
        if (strcmp(v.entries[e].name, GCODE_NAME) == 0) gcode = &v.entries[e];
    }
    const uint32_t room = v.directoryOffset - 30 - gcode->compressedSize;

    struct Patch { size_t field; int width; uint32_t value; Result want; const char* msg; };
    const Patch patches[] = {
        {8, 2, 0x0001, Result::Unsupported, "an encrypted entry is unsupported"},
        {8, 2, 0x0809, Result::Unsupported, "the encryption bit counts among other flags"},
        {8, 2, 0x0808, Result::Ok, "data descriptor and UTF-8 name flags are fine"},
        {10, 2, 9, Result::Unsupported, "deflate64 is unsupported"},
        {10, 2, 1, Result::Unsupported, "method 1 is unsupported"},
        {10, 2, 93, Result::Unsupported, "zstd is unsupported"},
        {10, 2, 0x0108, Result::Unsupported, "the method is read as a whole 16-bit field"},
        {20, 4, 0xFFFFFFFFu, Result::Unsupported, "zip64 mark in the compressed size"},
        {24, 4, 0xFFFFFFFFu, Result::Unsupported, "zip64 mark in the uncompressed size"},
        {42, 4, 0xFFFFFFFFu, Result::Unsupported, "zip64 mark in the local header offset"},
        {34, 2, 1, Result::Unsupported, "an entry on another disk is unsupported"},
        {42, 4, room, Result::Ok, "an entry that ends exactly at the directory is accepted"},
        {42, 4, room + 1, Result::BadData, "an entry that runs into the directory is refused"},
        {42, 4, 0xFFFFFFF0u, Result::BadData, "offset plus size past 4 GB does not wrap into range"},
    };
    for (const Patch& p : patches) {
        Bytes directory = clean;
        if (p.width == 2) put16(directory, at + p.field, static_cast<uint16_t>(p.value));
        else put32(directory, at + p.field, p.value);
        CHECK(lookUp(directory, where) == p.want, p.msg);
    }

    Bytes directory = clean;
    put16(directory, at + 10, BambuZip::METHOD_STORED);
    CHECK(lookUp(directory, where) == Result::BadData, "a stored entry whose two sizes differ is refused");
    put32(directory, at + 24, gcode->compressedSize);
    CHECK(lookUp(directory, where) == Result::Ok, "a stored entry whose two sizes agree is accepted");

    directory = clean;
    put16(directory, otherAt + 8, 0x0001);
    put16(directory, otherAt + 10, 99);
    put32(directory, otherAt + 20, 0xFFFFFFFFu);
    put32(directory, otherAt + 42, 0xFFFFFFFFu);
    CHECK(lookUp(directory, where) == Result::Ok, "what another entry holds does not matter");
    CHECK(lookUp(directory, where, "Metadata/plate_1") == Result::Unsupported, "until that entry is the one asked for");
}

static void testLocalHeader() {
    const BambuZipVector& streamed = BAMBU_ZIP_VECTORS[1];
    const BambuZipVector& byHand = BAMBU_ZIP_VECTORS[2];
    uint32_t dataOffset = 0;

    const BambuZipVectorEntry* gcode = nullptr;
    for (size_t e = 0; e < streamed.entryCount; e++) {
        if (strcmp(streamed.entries[e].name, GCODE_NAME) == 0) gcode = &streamed.entries[e];
    }
    const uint8_t* local = streamed.file + gcode->localHeaderOffset;
    CHECK((gcode->flags & BambuZip::FLAG_DATA_DESCRIPTOR) && gcode->compressedSize > 0 &&
          BambuZip::le32(local + 14) == 0 && BambuZip::le32(local + 18) == 0 && BambuZip::le32(local + 22) == 0,
          "with a data descriptor the local header holds no CRC or sizes; the directory does");

    bool differs = false;
    const Bytes directory = directoryOf(byHand);
    for (size_t e = 0; e < byHand.entryCount; e++) {
        const size_t at = centralHeaderAt(directory, byHand.entries[e].name);
        const uint32_t central = 30 + BambuZip::le16(directory.data() + at + 28) + BambuZip::le16(directory.data() + at + 30);
        if (central != byHand.entries[e].dataOffset) differs = true;
    }
    CHECK(differs, "set-up: the hand-made archive has local lengths unlike the central ones");

    Bytes header(local, local + 30);
    CHECK(BambuZip::localDataOffset(header.data(), 30, &dataOffset) == Result::Ok && dataOffset == gcode->dataOffset,
          "30 bytes of local header are enough");
    CHECK(BambuZip::localDataOffset(header.data(), 29, &dataOffset) == Result::BadData,
          "29 bytes are not a local header");
    header[2] ^= 0x04;
    CHECK(BambuZip::localDataOffset(header.data(), 30, &dataOffset) == Result::BadData,
          "a wrong local signature is refused");
    header.assign(local, local + 30);
    put16(header, 26, 0xFFFF);
    put16(header, 28, 0xFFFF);
    CHECK(BambuZip::localDataOffset(header.data(), 30, &dataOffset) == Result::Ok && dataOffset == 30 + 2 * 65535u,
          "the longest name and extra field add up without wrapping");
    put16(header, 26, 0x0100);
    put16(header, 28, 0x0002);
    CHECK(BambuZip::localDataOffset(header.data(), 30, &dataOffset) == Result::Ok && dataOffset == 30 + 256 + 2,
          "both lengths are read as 16-bit little-endian fields");

    BambuZipEntry entry = {};
    entry.localHeaderOffset = 100;
    entry.compressedSize = 50;
    BambuZipDirectory where = {};
    where.offset = 200;
    uint32_t start = 0;
    CHECK(BambuZip::dataStart(entry, where, 50, &start) == Result::Ok && start == 150,
          "bytes that end where the directory starts are usable");
    CHECK(BambuZip::dataStart(entry, where, 51, &start) == Result::BadData,
          "bytes that run into the directory are refused");
    entry.localHeaderOffset = 0xFFFFFF00u;
    where.offset = 0xFFFFFFF0u;
    CHECK(BambuZip::dataStart(entry, where, 256, &start) == Result::BadData,
          "a start past 4 GB does not wrap back into the file");
}

struct FileSource {
    FILE* file;
    uint64_t left;  // packed bytes not read from the file yet
    size_t have;
    size_t at;
    uint8_t buffer[4096];
};

static int readFile(void* ctx) {
    FileSource* s = static_cast<FileSource*>(ctx);
    if (s->at == s->have) {
        const size_t want = static_cast<size_t>(std::min<uint64_t>(s->left, sizeof(s->buffer)));
        s->have = want ? fread(s->buffer, 1, want, s->file) : 0;
        s->at = 0;
        s->left -= s->have;
        if (s->have == 0) return -1;
    }
    return s->buffer[s->at++];
}

struct GcodeSink {
    BambuGcodeUsage* usage;
    BambuCrc32 crc;
    uint64_t total;
    uint64_t limit;
};

static bool feedGcode(void* ctx, const uint8_t* data, size_t len) {
    GcodeSink* s = static_cast<GcodeSink*>(ctx);
    if (s->total + len > s->limit) return false;
    s->total += len;
    s->crc.update(data, len);
    s->usage->feed(reinterpret_cast<const char*>(data), len);
    return true;
}

static bool readAt(FILE* f, long offset, uint8_t* out, size_t len) {
    return fseek(f, offset, SEEK_SET) == 0 && fread(out, 1, len, f) == len;
}

static bool reportRealFileFrom(FILE* f, const char* name) {
    if (fseek(f, 0, SEEK_END) != 0) return false;
    const long fileSize = ftell(f);
    if (fileSize <= 0) return false;
    const size_t tailLen = std::min<size_t>(static_cast<size_t>(fileSize), BambuZip::MAX_TAIL_SIZE);
    Bytes tail(tailLen);
    BambuZipDirectory where = {};
    if (!readAt(f, fileSize - static_cast<long>(tailLen), tail.data(), tailLen) ||
        BambuZip::findDirectory(tail.data(), tailLen, static_cast<uint32_t>(fileSize), &where) != Result::Ok) return false;
    printf("  real file: %ld bytes, directory %lu bytes at %lu, %u entries\n", fileSize,
           static_cast<unsigned long>(where.size), static_cast<unsigned long>(where.offset), where.entryCount);

    Bytes directory(where.size);
    BambuZipEntry entry = {};
    if (!readAt(f, where.offset, directory.data(), directory.size()) ||
        BambuZip::findEntry(directory.data(), directory.size(), where, name, &entry) != Result::Ok) return false;
    printf("  real file: %s method %u flags 0x%04X packed %lu unpacked %lu crc 0x%08lX local header at %lu\n", name,
           entry.method, entry.flags, static_cast<unsigned long>(entry.compressedSize),
           static_cast<unsigned long>(entry.uncompressedSize), static_cast<unsigned long>(entry.crc32),
           static_cast<unsigned long>(entry.localHeaderOffset));

    uint8_t local[BambuZip::LOCAL_HEADER_SIZE];
    uint32_t dataOffset = 0;
    if (!readAt(f, entry.localHeaderOffset, local, sizeof(local)) ||
        BambuZip::localDataOffset(local, sizeof(local), &dataOffset) != Result::Ok ||
        entry.method != BambuZip::METHOD_DEFLATE ||
        static_cast<uint64_t>(entry.localHeaderOffset) + dataOffset + entry.compressedSize > where.offset ||
        fseek(f, static_cast<long>(static_cast<uint64_t>(entry.localHeaderOffset) + dataOffset), SEEK_SET) != 0) return false;

    static BambuUsageRow rows[8192];
    BambuGcodeUsage usage(rows, 8192);
    static FileSource source;
    source = {f, entry.compressedSize, 0, 0, {}};
    GcodeSink sink = {&usage, BambuCrc32(), 0, entry.uncompressedSize};
    const auto start = std::chrono::steady_clock::now();
    const BambuInflate::Result result = inflater.run(window, readFile, &source, feedGcode, &sink);
    const bool usageOk = usage.finish();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

    printf("  real file: inflate result %d, %llu bytes in, %llu bytes out, crc 0x%08lX, %.0f ms\n", static_cast<int>(result),
           static_cast<unsigned long long>(inflater.bytesIn()), static_cast<unsigned long long>(inflater.bytesOut()),
           static_cast<unsigned long>(sink.crc.value()), ms);
    printf("  real file: ok=%d layers=%u rows=%zu changes=%lu\n", usageOk, usage.layerCount(), usage.rowCount(),
           static_cast<unsigned long>(usage.filamentChanges()));
    for (uint8_t i = 0; i < BambuGcodeUsage::MAX_FILAMENTS; i++) {
        const float g = usage.totalGrams(i);
        if (g > 0) printf("  real file: filament %u = %.2f g\n", i, g);
    }
    return result == BambuInflate::Result::Ok && inflater.bytesIn() == entry.compressedSize &&
           inflater.bytesOut() == entry.uncompressedSize && sink.crc.value() == entry.crc32 && usageOk;
}

static void reportRealFile() {
    const char* path = getenv("SPOOLSENSE_BAMBU_3MF");
    if (!path) return;
    const char* name = getenv("SPOOLSENSE_BAMBU_ENTRY");
    FILE* f = fopen(path, "rb");
    if (!f) { printf("  cannot open %s\n", path); failures++; return; }
    const bool ok = reportRealFileFrom(f, name ? name : GCODE_NAME);
    fclose(f);
    CHECK(ok, "real file: directory, entry, unpacked size, CRC and gcode table all hold");
}

int main() {
    printf("=== Bambu zip tests ===\n");
    testVectors();
    testEndRecord();
    testEndRecordChoice();
    testNames();
    testDamagedDirectory();
    testSignatureRecord();
    testEntryRules();
    testLocalHeader();
    reportRealFile();
    printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
