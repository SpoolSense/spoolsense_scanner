/* Boundary and cross-stage tests for the OpenTag3D v2.004 MFI Load field.
 *
 * The v2.004 spec puts MFI Load in a 2-byte gram field at 0xAB (scaling
 * 0.001 kg), deprecates the 1-byte 10 g-step field at 0xA9 (scaling
 * 0.01 kg) as fallback-only, and requires the new field to win when both
 * are set. v1 keeps its 1-byte 10 g-step field at 0xA9; 0xAB stays the
 * diameter tolerance. Expected values here come from the spec text and
 * examples (216 -> 2.16 kg, 2160 -> 2.16 kg, 325 -> 0.325 kg), not from
 * the codec. Plain C, PASS/FAIL per check, non-zero exit on any failure. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "opentag3d_lib.h"
#include "opentag3d_v1_map.h"
#include "opentag3d_v2_map.h"

static int failures = 0;

#define CHECK(cond, name)                                          \
    do {                                                           \
        if (cond) {                                                \
            printf("  PASS  %s\n", name);                          \
        } else {                                                   \
            printf("  FAIL  %s\n", name);                          \
            failures++;                                            \
        }                                                          \
    } while (0)

static void put_u16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)(v & 0xFF); }

/* Minimal v2 record: version + the bytes the MFI decode reads. */
static void build_v2_mfi(uint8_t *buf, uint16_t version) {
    memset(buf, 0, OT3D_V2_MAP_SIZE);
    put_u16(buf + OT3D_V2_OFF_TAG_VERSION, version);
}

/* Minimal 187-byte v1 record with the mfi triple and tolerance set. */
static void build_v1_mfi(uint8_t *buf) {
    memset(buf, 0, OT3D_EXTENDED_MIN);
    put_u16(buf + 0x00, 1000);
    buf[OT3D_V1_OFF_MFI_LOAD] = 216;   /* 2160 g */
    buf[OT3D_V1_OFF_MFI_VALUE] = 63;
    buf[OT3D_V1_OFF_TOLERANCE] = 10;
}

int main(void) {
    printf("=== OpenTag3D v2.004 MFI load boundaries ===\n");
    opentag3d_t chk;
    opentag3d_result_t r;
    uint8_t raw[OT3D_MAX_PAYLOAD_SIZE];
    uint8_t snapshot[OT3D_MAX_PAYLOAD_SIZE];
    size_t len;
    int isolated;

    /* A: literal pins the codec must agree with — v1 map unchanged by 2.004,
     * and the patch presence bit unchanged by the field resize. */
    printf("[A] map + presence-bit literal pins\n");
    CHECK(OT3D_V1_OFF_MFI_LOAD == 0xA9 && OT3D_V1_LEN_MFI_LOAD == 1,
          "A: v1 mfi_load stays @0xA9/1");
    CHECK(OT3D_V1_OFF_TOLERANCE == 0xAB && OT3D_V1_LEN_TOLERANCE == 1,
          "A: v1 tolerance stays @0xAB/1");
    CHECK(OT3D_PATCH_MFI_LOAD == (1ULL << 25), "A: OT3D_PATCH_MFI_LOAD is bit 25");

    /* B: v2 decode record-cut boundaries around the 2-byte field.
     * len 0xAB: 0xAB itself is missing -> fallback. len 0xAD: field ends
     * exactly at the record end -> complete, new field wins, no fallback. */
    printf("[B] v2 decode cut at 0xAB and exact field end 0xAD\n");
    build_v2_mfi(raw, 2000);
    raw[0xA9] = 200; raw[0xAB] = 0x08; raw[0xAC] = 0x70;
    r = opentag3d_decode(raw, 0xAB, &chk);
    CHECK(r == OT3D_OK && chk.mfi_load_g == 2000,
          "B: record ending before 0xAB falls back to 0xA9 (200 -> 2000 g)");
    raw[0xA9] = 0;
    r = opentag3d_decode(raw, 0xAB, &chk);
    CHECK(r == OT3D_OK && chk.mfi_load_g == 0, "B: cut before both fields -> 0");
    raw[0xA9] = 216; raw[0xAB] = 0x0B; raw[0xAC] = 0xB8;
    r = opentag3d_decode(raw, 0xAD, &chk);
    CHECK(r == OT3D_OK && chk.mfi_load_g == 3000,
          "B: field complete at exact record end 0xAD wins over 0xA9 (3000 g)");

    /* C: spec example 325 = 0.325 kg decodes unscaled. */
    printf("[C] spec example 325 g\n");
    build_v2_mfi(raw, 2004);
    put_u16(raw + OT3D_V2_OFF_MFI_LOAD, 325);
    r = opentag3d_decode(raw, OT3D_V2_MAP_SIZE, &chk);
    CHECK(r == OT3D_OK && chk.mfi_load_g == 325, "C: {01 45} at 0xAB -> 325 g");

    /* D: v1 decode step and cut boundaries. */
    printf("[D] v1 decode step + cut boundaries\n");
    build_v1_mfi(raw);
    raw[0xA9] = 255;
    r = opentag3d_decode(raw, OT3D_EXTENDED_MIN, &chk);
    CHECK(r == OT3D_OK && chk.mfi_load_g == 2550, "D: v1 byte 255 -> 2550 g");
    raw[0xA9] = 1;
    r = opentag3d_decode(raw, OT3D_EXTENDED_MIN, &chk);
    CHECK(r == OT3D_OK && chk.mfi_load_g == 10, "D: v1 byte 1 -> 10 g");
    raw[0xA9] = 216;
    r = opentag3d_decode(raw, 0xA9, &chk);
    CHECK(r == OT3D_OK && chk.mfi_load_g == 0, "D: v1 record ending before 0xA9 -> 0");
    r = opentag3d_decode(raw, 0xAA, &chk);
    CHECK(r == OT3D_OK && chk.mfi_load_g == 2160, "D: v1 record ending at 0xA9 reads the byte");

    /* E: v2 encode — 2004 stamps its version bytes, and the 2-byte field
     * round-trips at both extremes without waking the fallback. */
    printf("[E] v2 encode stamp + round-trip extremes\n");
    {
        opentag3d_t enc;
        uint8_t ebuf[OT3D_V2_MAP_SIZE];
        int n;

        memset(&enc, 0, sizeof(enc));
        enc.tag_version = 2004;
        enc.mfi_load_g = 65535;
        n = opentag3d_encode(&enc, ebuf, sizeof(ebuf));
        CHECK(n == OT3D_V2_MAP_SIZE && ebuf[0x00] == 0x07 && ebuf[0x01] == 0xD4,
              "E: v2 2004 stamps version bytes {07 D4}");
        r = opentag3d_decode(ebuf, n, &chk);
        CHECK(r == OT3D_OK && chk.tag_version == 2004 && chk.mfi_load_g == 65535,
              "E: 65535 g round-trips (no fallback at 0xA9)");

        memset(&enc, 0, sizeof(enc));
        enc.tag_version = 2004;
        enc.mfi_load_g = 1;
        n = opentag3d_encode(&enc, ebuf, sizeof(ebuf));
        CHECK(n == OT3D_V2_MAP_SIZE && ebuf[0xAB] == 0x00 && ebuf[0xAC] == 0x01,
              "E: 1 g encodes {00 01} big-endian at 0xAB");
        r = opentag3d_decode(ebuf, n, &chk);
        CHECK(r == OT3D_OK && chk.mfi_load_g == 1, "E: 1 g round-trips");
    }

    /* F: v1 encode step boundaries — exact top step, truncation into a
     * step, and values below one step. */
    printf("[F] v1 encode step boundaries\n");
    {
        opentag3d_t enc;
        uint8_t ebuf[OT3D_EXTENDED_MIN];
        int n;

        memset(&enc, 0, sizeof(enc));
        enc.tag_version = 1000;
        enc.mfi_load_g = 2550;
        n = opentag3d_encode(&enc, ebuf, sizeof(ebuf));
        CHECK(n == OT3D_EXTENDED_MIN && ebuf[0xA9] == 255, "F: v1 2550 g -> byte 255");
        r = opentag3d_decode(ebuf, n, &chk);
        CHECK(r == OT3D_OK && chk.mfi_load_g == 2550, "F: v1 2550 g round-trips");

        enc.mfi_load_g = 2551;
        n = opentag3d_encode(&enc, ebuf, sizeof(ebuf));
        CHECK(n == OT3D_EXTENDED_MIN && ebuf[0xA9] == 255, "F: v1 2551 g truncates to byte 255");

        enc.mfi_load_g = 9;
        n = opentag3d_encode(&enc, ebuf, sizeof(ebuf));
        CHECK(n == OT3D_EXTENDED_MIN && ebuf[0xA9] == 0, "F: v1 9 g truncates below one step -> 0");

        enc.mfi_load_g = 10;
        n = opentag3d_encode(&enc, ebuf, sizeof(ebuf));
        r = opentag3d_decode(ebuf, n, &chk);
        CHECK(n == OT3D_EXTENDED_MIN && ebuf[0xA9] == 1 && r == OT3D_OK && chk.mfi_load_g == 10,
              "F: v1 10 g -> byte 1 round-trips");
    }

    /* G: cross-stage patch cases the nominal-table tests do not reach. */
    printf("[G] mfi load patch cross-stage cases\n");
    {
        opentag3d_patch_t p;

        /* G1: legacy-only v2 tag (0xAB zero, 0xA9 = 216 -> baseline 2160 g),
         * patch 2165 differs from the baseline -> the new field is written
         * and then wins over the untouched fallback byte on decode. */
        memset(raw, 0, sizeof(raw));
        build_v2_mfi(raw, 2000);
        raw[0xA9] = 216;
        len = OT3D_V2_MAP_SIZE;
        memcpy(snapshot, raw, sizeof(raw));
        memset(&p, 0, sizeof(p));
        p.present = OT3D_PATCH_MFI_LOAD;
        p.values.mfi_load_g = 2165;
        r = opentag3d_patch_payload(raw, &len, OT3D_MAX_PAYLOAD_SIZE, &p);
        isolated = 1;
        for (size_t i = 0; i < OT3D_V2_MAP_SIZE; i++) {
            if (i == 0xAB || i == 0xAC) continue;
            if (raw[i] != snapshot[i]) isolated = 0;
        }
        CHECK(r == OT3D_OK && len == OT3D_V2_MAP_SIZE &&
              raw[0xAB] == 0x08 && raw[0xAC] == 0x75 && raw[0xA9] == 216 && isolated,
              "G1: legacy-only tag patched 2165 writes {08 75}, keeps 0xA9");
        r = opentag3d_decode(raw, len, &chk);
        CHECK(r == OT3D_OK && chk.mfi_load_g == 2165,
              "G1: patched new field wins over the fallback byte (2165 g)");

        /* G2: clear on a tag where BOTH fields are set (decode 3000 g) —
         * both ranges zero and decode returns 0. */
        memset(raw, 0, sizeof(raw));
        build_v2_mfi(raw, 2000);
        raw[0xA9] = 216;
        put_u16(raw + OT3D_V2_OFF_MFI_LOAD, 3000);
        len = OT3D_V2_MAP_SIZE;
        memset(&p, 0, sizeof(p));
        p.present = OT3D_PATCH_MFI_LOAD;
        p.values.mfi_load_g = 0;
        r = opentag3d_patch_payload(raw, &len, OT3D_MAX_PAYLOAD_SIZE, &p);
        r = r == OT3D_OK ? opentag3d_decode(raw, len, &chk) : r;
        CHECK(r == OT3D_OK && raw[0xA9] == 0 && raw[0xAB] == 0 && raw[0xAC] == 0 &&
              chk.mfi_load_g == 0, "G2: clear on both-set tag zeroes 0xA9 and 0xAB..0xAC");

        /* G3: multi-field patch — clearing mfi load alongside a measured
         * weight change applies both and still zeroes the deprecated byte. */
        memset(raw, 0, sizeof(raw));
        build_v2_mfi(raw, 2000);
        raw[0xA9] = 216;
        put_u16(raw + OT3D_V2_OFF_MEASURED_WEIGHT, 1000);
        len = OT3D_V2_MAP_SIZE;
        memset(&p, 0, sizeof(p));
        p.present = OT3D_PATCH_MFI_LOAD | OT3D_PATCH_MEASURED_WEIGHT;
        p.values.mfi_load_g = 0;
        p.values.measured_filament_weight_g = 500;
        r = opentag3d_patch_payload(raw, &len, OT3D_MAX_PAYLOAD_SIZE, &p);
        r = r == OT3D_OK ? opentag3d_decode(raw, len, &chk) : r;
        CHECK(r == OT3D_OK && raw[0xA9] == 0 && chk.mfi_load_g == 0 &&
              chk.measured_filament_weight_g == 500,
              "G3: mfi clear + weight change apply together, 0xA9 zeroed");

        /* G4: v1 no-op window edges — stored byte 216 covers 2160..2169 g.
         * 2159 must rewrite down to 215; 2169 must rewrite nothing. */
        memset(raw, 0, sizeof(raw));
        build_v1_mfi(raw);
        len = OT3D_EXTENDED_MIN;
        memcpy(snapshot, raw, sizeof(raw));
        memset(&p, 0, sizeof(p));
        p.present = OT3D_PATCH_MFI_LOAD;
        p.values.mfi_load_g = 2159;
        r = opentag3d_patch_payload(raw, &len, OT3D_MAX_PAYLOAD_SIZE, &p);
        CHECK(r == OT3D_OK && len == OT3D_EXTENDED_MIN && raw[0xA9] == 215 &&
              raw[0xAA] == 63 && raw[0xAB] == 10,
              "G4: v1 2159 g (below the stored step) rewrites 0xA9 to 215");
        r = opentag3d_decode(raw, len, &chk);
        CHECK(r == OT3D_OK && chk.mfi_load_g == 2150, "G4: v1 patched byte decodes 2150 g");

        p.values.mfi_load_g = 2169;
        raw[0xA9] = 216;
        memcpy(snapshot, raw, sizeof(raw));
        r = opentag3d_patch_payload(raw, &len, OT3D_MAX_PAYLOAD_SIZE, &p);
        CHECK(r == OT3D_OK && len == OT3D_EXTENDED_MIN && memcmp(raw, snapshot, len) == 0,
              "G4: v1 2169 g (top of the stored step) is a no-op");

        /* G5: v1 patch to the exact clamp edge — 2550 g writes byte 255. */
        p.values.mfi_load_g = 2550;
        r = opentag3d_patch_payload(raw, &len, OT3D_MAX_PAYLOAD_SIZE, &p);
        r = r == OT3D_OK ? opentag3d_decode(raw, len, &chk) : r;
        CHECK(r == OT3D_OK && raw[0xA9] == 255 && chk.mfi_load_g == 2550,
              "G5: v1 patch 2550 g writes byte 255, decodes 2550");
    }

    /* H: v2 clear on a record too short to hold 0xAB..0xAC. The baseline
     * load lives only in the deprecated 0xA9 byte, so the clear zeroes that
     * byte in place instead of growing the record past capacity; a nonzero
     * write past capacity is still rejected. */
    printf("[H] v2 mfi clear below capacity (short record)\n");
    {
        opentag3d_patch_t p;

        memset(&p, 0, sizeof(p));
        p.present = OT3D_PATCH_MFI_LOAD;
        p.values.mfi_load_g = 0;

        memset(raw, 0, sizeof(raw));
        build_v2_mfi(raw, 2000);
        raw[0xA9] = 216;                        /* baseline decodes 2160 g */
        len = 0xAA;
        memset(raw + 0xAA, 0x77, 4);            /* past capacity: must stay */
        memcpy(snapshot, raw, sizeof(raw));
        r = opentag3d_patch_payload(raw, &len, 0xAA, &p);
        r = r == OT3D_OK ? opentag3d_decode(raw, len, &chk) : r;
        CHECK(r == OT3D_OK && len == 0xAA && raw[0xA9] == 0 &&
              chk.mfi_load_g == 0 && memcmp(raw + 0xAA, snapshot + 0xAA, 4) == 0,
              "H1: clear at capacity 0xAA zeroes 0xA9 in place, no growth");

        memset(raw, 0, sizeof(raw));
        build_v2_mfi(raw, 2000);
        raw[0xA9] = 216;
        len = 0xAA;
        r = opentag3d_patch_payload(raw, &len, 0xAC, &p);
        r = r == OT3D_OK ? opentag3d_decode(raw, len, &chk) : r;
        CHECK(r == OT3D_OK && len == 0xAA && raw[0xA9] == 0 && chk.mfi_load_g == 0,
              "H2: clear at capacity 0xAC stays in place, len unchanged");

        /* Nonzero writes keep the capacity check: growth to 0xAD refused. */
        memset(raw, 0, sizeof(raw));
        build_v2_mfi(raw, 2000);
        raw[0xA9] = 216;
        len = 0xA9;
        memcpy(snapshot, raw, sizeof(raw));
        p.values.mfi_load_g = 2160;
        r = opentag3d_patch_payload(raw, &len, 0xAC, &p);
        CHECK(r == OT3D_PARSE_ERROR && len == 0xA9 && memcmp(raw, snapshot, 0xAD) == 0,
              "H3: nonzero write past capacity 0xAC still rejected atomically");
        p.values.mfi_load_g = 0;

        /* A short clear with room to grow still extends to 0xAD and zeroes
         * both the fallback byte and the new field. */
        memset(raw, 0, sizeof(raw));
        build_v2_mfi(raw, 2000);
        raw[0xA9] = 216;
        len = 0xAA;
        r = opentag3d_patch_payload(raw, &len, OT3D_MAX_PAYLOAD_SIZE, &p);
        r = r == OT3D_OK ? opentag3d_decode(raw, len, &chk) : r;
        CHECK(r == OT3D_OK && len == 0xAD && raw[0xA9] == 0 && raw[0xAB] == 0 &&
              raw[0xAC] == 0 && chk.mfi_load_g == 0,
              "H4: short clear with capacity grows to 0xAD, zeroes 0xA9..0xAC");

        /* H5: len = capacity = 0xAC with a stale nonzero 0xAB. The two-byte
         * field is incomplete, so the baseline comes from 0xA9; the clear must
         * also zero the 0xAB byte already inside the record, or a later growth
         * through 0xAC decodes it as a bogus load. */
        memset(raw, 0, sizeof(raw));
        build_v2_mfi(raw, 2000);
        raw[0xA9] = 216;                        /* baseline decodes 2160 g */
        raw[0xAB] = 0x08;                       /* stale half of the field */
        len = 0xAC;
        r = opentag3d_patch_payload(raw, &len, 0xAC, &p);
        CHECK(r == OT3D_OK && len == 0xAC && raw[0xA9] == 0 && raw[0xAB] == 0,
              "H5: clear at capacity 0xAC zeroes 0xA9 and the in-record 0xAB byte");
        r = opentag3d_decode(raw, len, &chk);
        CHECK(r == OT3D_OK && chk.mfi_load_g == 0, "H5: short record decodes 0 after the clear");
        len = 0xAD;                             /* a later patch grows the record */
        r = opentag3d_decode(raw, len, &chk);
        CHECK(r == OT3D_OK && chk.mfi_load_g == 0,
              "H5: growth through 0xAC still decodes 0 (no stale 0x08 00)");
    }

    printf("%s: %d failure(s)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
