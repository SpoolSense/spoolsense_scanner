#ifndef BAMBU_SPOOL_NOTES_H
#define BAMBU_SPOOL_NOTES_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

// BambuSpoolNotes — what the scanner remembers about each spool that is
// linked to a printer tray (issue #389): its material as the tag gave it and
// the grams left. BambuTrayLinks knows which spool is in which tray; this
// table only feeds the screen and the web page, so a lost or refused table
// costs a number on the display, never a deduction. The material and colour
// are what the spool is, to compare with what the printer has set.

struct BambuSpoolNote {
    static constexpr size_t UID_MAX = 16;
    static constexpr size_t TYPE_MAX = 16;
    static constexpr int32_t GRAMS_UNKNOWN = -1;

    char uid[UID_MAX + 1];
    char type[TYPE_MAX];
    int32_t gramsLeft;
    bool hasColor;
    uint8_t color[3];  // RGB, valid when hasColor
};

class BambuSpoolNotes {
public:
    static constexpr size_t MAX_NOTES = 16;
    static constexpr uint8_t BLOB_VERSION = 2;
    static constexpr size_t BLOB_HEADER_SIZE = 2;
    static constexpr size_t BLOB_NOTE_SIZE = (BambuSpoolNote::UID_MAX + 1) + BambuSpoolNote::TYPE_MAX + 4 + 4;
    // Version 1 had no colour; a stored table of that version still loads.
    static constexpr size_t BLOB_NOTE_SIZE_V1 = BLOB_NOTE_SIZE - 4;
    static constexpr size_t MAX_BLOB_SIZE = BLOB_HEADER_SIZE + MAX_NOTES * BLOB_NOTE_SIZE;

    size_t count() const { return count_; }
    const BambuSpoolNote* note(size_t i) const { return i < count_ ? &notes_[i] : nullptr; }

    const BambuSpoolNote* find(const char* uid) const {
        const size_t at = indexOf(uid);
        return at < count_ ? &notes_[at] : nullptr;
    }

    // Adds the spool or replaces what was known about it; rgb may be null
    // when the colour is not known. False when the uid is empty or too long,
    // or the table is full; nothing changes then.
    bool set(const char* uid, const char* type, int32_t gramsLeft, const uint8_t* rgb = nullptr) {
        if (!validUid(uid)) return false;
        size_t at = indexOf(uid);
        if (at == count_) {
            if (count_ == MAX_NOTES) return false;
            count_++;
        }
        BambuSpoolNote& note = notes_[at];
        memset(&note, 0, sizeof(note));
        memcpy(note.uid, uid, strlen(uid));
        if (type) strncpy(note.type, type, sizeof(note.type) - 1);
        note.gramsLeft = cleanGrams(gramsLeft);
        if (rgb) {
            note.hasColor = true;
            memcpy(note.color, rgb, sizeof(note.color));
        }
        return true;
    }

    // True when the spool is known and its material changed. The grams and
    // colour stay as they are.
    bool setType(const char* uid, const char* type) {
        const size_t at = indexOf(uid);
        if (at == count_ || !type) return false;
        BambuSpoolNote& note = notes_[at];
        char clean[sizeof(note.type)] = {};
        strncpy(clean, type, sizeof(clean) - 1);
        if (strcmp(note.type, clean) == 0) return false;
        memcpy(note.type, clean, sizeof(note.type));
        return true;
    }

    // True when the spool is known and its colour changed.
    bool setColor(const char* uid, const uint8_t rgb[3]) {
        const size_t at = indexOf(uid);
        if (at == count_ || !rgb) return false;
        BambuSpoolNote& note = notes_[at];
        if (note.hasColor && memcmp(note.color, rgb, sizeof(note.color)) == 0) return false;
        note.hasColor = true;
        memcpy(note.color, rgb, sizeof(note.color));
        return true;
    }

    // True when the spool is known and its grams changed.
    bool setGrams(const char* uid, int32_t gramsLeft) {
        const size_t at = indexOf(uid);
        const int32_t grams = cleanGrams(gramsLeft);
        if (at == count_ || notes_[at].gramsLeft == grams) return false;
        notes_[at].gramsLeft = grams;
        return true;
    }

    // Takes grams off a spool whose grams are known, never below zero. True
    // when the number changed.
    bool use(const char* uid, float grams) {
        const size_t at = indexOf(uid);
        if (at == count_ || notes_[at].gramsLeft == BambuSpoolNote::GRAMS_UNKNOWN || !(grams > 0.0f)) return false;
        const float left = static_cast<float>(notes_[at].gramsLeft) - grams;
        const int32_t rounded = left <= 0.0f ? 0 : static_cast<int32_t>(left + 0.5f);
        if (rounded == notes_[at].gramsLeft) return false;
        notes_[at].gramsLeft = rounded;
        return true;
    }

    // Drops every note whose spool keep(uid) does not want. True when any went.
    template <typename Keep> bool prune(Keep keep) {
        size_t kept = 0;
        for (size_t i = 0; i < count_; i++) {
            if (!keep(notes_[i].uid)) continue;
            if (kept != i) notes_[kept] = notes_[i];
            kept++;
        }
        const bool changed = kept != count_;
        count_ = kept;
        return changed;
    }

    size_t blobSize() const { return BLOB_HEADER_SIZE + count_ * BLOB_NOTE_SIZE; }

    // Byte by byte, so the blob is the same from every compiler. 0 when the
    // buffer is missing or too small.
    size_t save(uint8_t* buffer, size_t capacity) const {
        if (!buffer || capacity < blobSize()) return 0;
        uint8_t* out = buffer;
        *out++ = BLOB_VERSION;
        *out++ = static_cast<uint8_t>(count_);
        for (size_t i = 0; i < count_; i++) {
            const BambuSpoolNote& note = notes_[i];
            memcpy(out, note.uid, sizeof(note.uid));
            out += sizeof(note.uid);
            memcpy(out, note.type, sizeof(note.type));
            out += sizeof(note.type);
            const uint32_t grams = static_cast<uint32_t>(note.gramsLeft);
            for (int shift = 0; shift < 32; shift += 8) *out++ = static_cast<uint8_t>(grams >> shift);
            *out++ = note.hasColor ? 1 : 0;
            memcpy(out, note.color, sizeof(note.color));
            out += sizeof(note.color);
        }
        return static_cast<size_t>(out - buffer);
    }

    // False, with an empty table, for anything save() could not have written.
    bool load(const uint8_t* buffer, size_t size) {
        count_ = 0;
        if (!buffer || size < BLOB_HEADER_SIZE || (buffer[0] != BLOB_VERSION && buffer[0] != 1)) return false;
        const bool withColor = buffer[0] == BLOB_VERSION;
        const size_t noteSize = withColor ? BLOB_NOTE_SIZE : BLOB_NOTE_SIZE_V1;
        const size_t count = buffer[1];
        if (count > MAX_NOTES || size != BLOB_HEADER_SIZE + count * noteSize) return false;
        const uint8_t* in = buffer + BLOB_HEADER_SIZE;
        for (size_t i = 0; i < count; i++) {
            BambuSpoolNote note;
            memcpy(note.uid, in, sizeof(note.uid));
            in += sizeof(note.uid);
            memcpy(note.type, in, sizeof(note.type));
            in += sizeof(note.type);
            uint32_t grams = 0;
            for (int shift = 0; shift < 32; shift += 8) grams |= static_cast<uint32_t>(*in++) << shift;
            note.gramsLeft = static_cast<int32_t>(grams);
            uint8_t hasColor = 0;
            memset(note.color, 0, sizeof(note.color));
            if (withColor) {
                hasColor = *in++;
                memcpy(note.color, in, sizeof(note.color));
                in += sizeof(note.color);
            }
            note.hasColor = hasColor == 1;
            // validUid also refuses a uid without an end.
            const bool colorBad = hasColor > 1 || (!note.hasColor && (note.color[0] | note.color[1] | note.color[2]) != 0);
            if (!validUid(note.uid) || !terminated(note.type, sizeof(note.type)) ||
                note.gramsLeft < BambuSpoolNote::GRAMS_UNKNOWN || colorBad || indexOf(note.uid) != count_) {
                count_ = 0;
                return false;
            }
            notes_[count_++] = note;
        }
        return true;
    }

private:
    static bool terminated(const char* text, size_t size) { return memchr(text, '\0', size) != nullptr; }

    static bool validUid(const char* uid) {
        if (!uid || uid[0] == '\0') return false;
        return memchr(uid, '\0', BambuSpoolNote::UID_MAX + 1) != nullptr;
    }

    static int32_t cleanGrams(int32_t grams) { return grams < 0 ? BambuSpoolNote::GRAMS_UNKNOWN : grams; }

    // count_ when the spool is not known.
    size_t indexOf(const char* uid) const {
        size_t i = 0;
        if (!uid) return count_;
        while (i < count_ && strcmp(notes_[i].uid, uid) != 0) i++;
        return i;
    }

    BambuSpoolNote notes_[MAX_NOTES] = {};
    size_t count_ = 0;
};

#endif // BAMBU_SPOOL_NOTES_H
