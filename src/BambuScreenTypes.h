#ifndef BAMBU_SCREEN_TYPES_H
#define BAMBU_SCREEN_TYPES_H

#include <stddef.h>
#include <stdint.h>

// What the scanner's screen shows about the printer in Bambu direct mode
// (issue #389): every tray the printer reports, the spool SpoolSense linked to
// it, and the print that is running. Plain data, filled by BambuManager and
// drawn by the screen code, so it can cross a task queue by value.

struct BambuScreenTray {
    static constexpr size_t TYPE_MAX = 16;
    static constexpr int32_t GRAMS_UNKNOWN = -1;

    uint8_t ams;   // unit id, as BambuSlot: 0..3, 33 for the AMS 3P, 254/255 external
    uint8_t slot;  // 0-based within the unit
    bool present;    // a spool is in the slot
    bool described;  // the printer knows its type
    bool hasColor;
    bool active;     // the printer is feeding from this tray now
    bool linked;     // a scanned spool is linked to this tray
    uint8_t color[3];  // RGB, valid when hasColor
    char type[TYPE_MAX];  // "PLA", "PETG-CF"; empty when not described
    int32_t gramsLeft;    // of the linked spool; GRAMS_UNKNOWN when not linked or not known

    // The linked spool as its tag or Spoolman describes it, and whether that
    // disagrees with what the printer has set for the tray (see BambuMatch).
    // The printer's own type and colour above are what the tray shows.
    char spoolType[TYPE_MAX];  // empty when not linked or not known
    bool spoolHasColor;
    uint8_t spoolColor[3];
    bool materialMismatch;
    bool colorMismatch;
};

struct BambuScreenState {
    static constexpr size_t MAX_TRAYS = 16;
    static constexpr size_t JOB_MAX = 32;
    static constexpr int8_t NO_TRAY = -1;

    enum class Phase : uint8_t {
        Offline,    // no link to the printer
        Idle,       // linked, nothing printing
        Preparing,  // a print started, the scanner is still reading its file
        Printing,
        Finished,   // the last print ran to the end and was counted
        Stopped,    // the last print was stopped or cancelled; what it used was counted
    };

    Phase phase;
    bool staged;          // a scanned spool waits to be put in a tray
    bool usageKnown;      // the grams figures of this print can be trusted
    int8_t activeIndex;   // index into trays, NO_TRAY when none is feeding
    uint8_t trayCount;
    uint8_t traysOmitted;  // reported trays left out for lack of room
    int32_t layer;        // 0 when not known
    int32_t totalLayers;  // 0 when not known
    float activeUsedGrams;  // what the active tray has used in this print so far
    char job[JOB_MAX];
    char stagedType[BambuScreenTray::TYPE_MAX];  // material of the staged spool, may be empty
    BambuScreenTray trays[MAX_TRAYS];  // in unit order, then slot order
};

#endif // BAMBU_SCREEN_TYPES_H
