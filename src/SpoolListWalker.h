#pragma once

#include <json.hpp>
#include <string.h>
#include "JsonPullValues.h"
#include "SpoolmanTags.h"


// Walks a Spoolman GET /api/v1/spool array, feeding each spool to the matcher.
// Returns false on parse error, truncation, empty body, or a missing closing ']' —
// callers must treat false as "lookup failed", never as "not found".
inline bool walkSpoolListForUid(::json::json_reader& reader, SpoolUidMatcher& m) {
    bool sawAnyNode = false;
    bool parseError = false;
    bool docComplete = false;  // saw the outer array close — reader stops silently on malformed JSON
    bool inElement = false;
    int nestLevel = 0;     // containers nested INSIDE the current element
    bool inExtra = false;  // directly inside the element's top-level "extra" object
    bool inTags = false;   // directly inside the element's top-level "tags" array

    while (reader.read()) {
        sawAnyNode = true;
        json::json_node_type nt = reader.node_type();
        if (nt == json::json_node_type::error) { parseError = true; break; }

        if (!inElement) {
            if (nt == json::json_node_type::object) {
                inElement = true;
                nestLevel = 0;
                inExtra = false;
                inTags = false;
                m.beginSpool();
            } else if (nt == json::json_node_type::end_array) {
                docComplete = true;
            }
            continue;
        }

        if (nt == json::json_node_type::object || nt == json::json_node_type::array) {
            nestLevel++;
            continue;
        }
        if (nt == json::json_node_type::end_object || nt == json::json_node_type::end_array) {
            if (nestLevel > 0) {
                nestLevel--;
                if (nestLevel == 0) { inExtra = false; inTags = false; }
                continue;
            }
            m.endSpool();
            inElement = false;
            continue;
        }

        if (nt == json::json_node_type::field) {
            char fieldName[16];
            const char* fv = reader.value();
            strncpy(fieldName, fv ? fv : "", sizeof(fieldName) - 1);
            fieldName[sizeof(fieldName) - 1] = '\0';
            bool topLevelField = (nestLevel == 0);
            bool fieldInExtra = (nestLevel == 1) && inExtra;
            bool fieldUidInTags = inTags && nestLevel == 2;
            if (!reader.read()) break;
            json::json_node_type vt = reader.node_type();
            if (vt == json::json_node_type::error) { parseError = true; break; }
            if (vt == json::json_node_type::object || vt == json::json_node_type::array) {
                // Field value is a container — count it so its closing brace
                // decrements instead of ending the element
                if (topLevelField) {
                    if (strcmp(fieldName, "tags") == 0) m.tagsKey();
                    if (vt == json::json_node_type::object && strcmp(fieldName, "extra") == 0) {
                        inExtra = true;
                    } else if (vt == json::json_node_type::array && strcmp(fieldName, "tags") == 0) {
                        inTags = true;
                    }
                }
                nestLevel++;
                continue;
            }
            if (topLevelField) {
                if (strcmp(fieldName, "id") == 0) {
                    int v;
                    if (readIntValue(reader, v)) m.spoolId(v);
                } else if (strcmp(fieldName, "archived") == 0) {
                    m.spoolArchived(vt == json::json_node_type::value &&
                                   reader.value_type() == json::json_value_type::boolean &&
                                   reader.value_bool());
                } else if (strcmp(fieldName, "tags") == 0) {
                    m.tagsKey();  // any value type, including null or a string
                }
            } else if (fieldInExtra && strcmp(fieldName, "nfc_id") == 0) {
                // The matcher only records a match, so skipping a cut value
                // keeps it from matching while it stays another tag's claim
                char buf[130];
                bool cut = false;
                readStringValue(reader, buf, sizeof(buf), &cut);
                if (!cut) m.nfcId(buf);
            } else if (fieldUidInTags && strcmp(fieldName, "uid") == 0 &&
                       reader.value_type() == json::json_value_type::none) {
                // htcw_json types numbers, booleans and null; a string is "none".
                // A numeric uid is malformed — its digits must not pass as hex.
                char buf[130];
                bool cut = false;
                if (readStringValue(reader, buf, sizeof(buf), &cut) && !cut) m.nativeTag(buf);
            }
        }
    }
    bool truncated = (reader.error() != json::json_error::none);

    return !(parseError || !sawAnyNode || truncated || !docComplete);
}

// Tier-1 lookup of a UID: id >= 0 found, -1 clean not-found (the only result
// a caller may create a spool on), -2 lookup failed or UID refused. A UID that
// does not normalize is refused before fetchList runs: no stored tag could
// ever match it, so a create on "not found" would add a new spool on every
// call. fetchList(matcher) streams the list into the matcher, false on failure.
template <typename FetchList>
inline int lookupSpoolForUid(const char* uid, SpoolUidMatcher& m, FetchList fetchList) {
    if (!m.begin(uid)) return -2;
    if (!fetchList(m)) return -2;
    int32_t winner = m.winnerId();
    return winner >= 0 ? winner : -1;
}

// Calls onField(name, reader) for each scalar field of the outermost object;
// nested containers are skipped. Returns false unless that object closes.
template <typename OnField>
inline bool walkTopLevelFields(json::json_reader& reader, OnField onField) {
    int depth = 0;
    while (reader.read()) {
        json::json_node_type nt = reader.node_type();
        if (nt == json::json_node_type::error) return false;
        if (nt == json::json_node_type::object || nt == json::json_node_type::array) {
            depth++;
            continue;
        }
        if (nt == json::json_node_type::end_object || nt == json::json_node_type::end_array) {
            if (--depth == 0) return reader.error() == json::json_error::none;
            continue;
        }
        if (nt != json::json_node_type::field || depth != 1) continue;
        char name[24];
        const char* fv = reader.value();
        strncpy(name, fv ? fv : "", sizeof(name) - 1);
        name[sizeof(name) - 1] = '\0';
        if (!reader.read()) return false;
        json::json_node_type vt = reader.node_type();
        if (vt == json::json_node_type::error) return false;
        if (vt == json::json_node_type::object || vt == json::json_node_type::array) {
            depth++;
            continue;
        }
        onField(name, reader);
    }
    return false;
}

// Spoolman 409 TagConflictMessage {message, spool_id, filament_id}; a null id
// stays -1. A partial body yields no holder at all — never act on half of it.
inline bool readTagConflict(json::json_reader& reader, int32_t& spoolId, int32_t& filamentId) {
    int32_t sp = -1;
    int32_t fil = -1;
    bool ok = walkTopLevelFields(reader, [&](const char* name, json::json_reader& r) {
        int v;
        if (strcmp(name, "spool_id") == 0 && readIntValue(r, v)) sp = v;
        else if (strcmp(name, "filament_id") == 0 && readIntValue(r, v)) fil = v;
    });
    spoolId = ok ? sp : -1;
    filamentId = ok ? fil : -1;
    return ok;
}

// GET /api/v1/info → "version" (e.g. "0.27.0").
inline bool readInfoVersion(json::json_reader& reader, char* out, size_t outSize) {
    bool found = false;
    if (outSize) out[0] = '\0';
    bool ok = walkTopLevelFields(reader, [&](const char* name, json::json_reader& r) {
        if (!found && strcmp(name, "version") == 0) found = readStringValue(r, out, outSize);
    });
    return ok && found;
}
