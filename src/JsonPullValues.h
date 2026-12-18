#pragma once

#include <json.hpp>
#include <stddef.h>

inline bool readIntValue(json::json_reader& reader, int& outValue) {
    if (reader.node_type() != json::json_node_type::value) {
        return false;
    }
    if (reader.value_type() == json::json_value_type::integer) {
        outValue = static_cast<int>(reader.value_int());
        return true;
    }
    if (reader.value_type() == json::json_value_type::real) {
        outValue = static_cast<int>(reader.value_real());
        return true;
    }
    return false;
}

inline bool readFloatValue(json::json_reader& reader, float& outValue) {
    if (reader.node_type() != json::json_node_type::value) {
        return false;
    }
    if (reader.value_type() == json::json_value_type::integer) {
        outValue = static_cast<float>(reader.value_int());
        return true;
    }
    if (reader.value_type() == json::json_value_type::real) {
        outValue = static_cast<float>(reader.value_real());
        return true;
    }
    return false;
}

// Copies the string at the reader into out. *truncated, when given, is set
// when characters did not fit.
inline bool readStringValue(json::json_reader& reader, char* out, size_t outSize,
                            bool* truncated = nullptr) {
    if (truncated != nullptr) *truncated = false;
    if (out == nullptr || outSize == 0) {
        return false;
    }
    out[0] = '\0';
    json::json_node_type node = reader.node_type();
    if (node != json::json_node_type::value &&
        node != json::json_node_type::value_part &&
        node != json::json_node_type::end_value_part) {
        return false;
    }

    size_t written = 0;
    auto append = [&]() {
        const char* v = reader.value();
        if (v == nullptr) return;
        while (*v != '\0' && written + 1 < outSize) {
            out[written++] = *v++;
        }
        out[written] = '\0';
        if (*v != '\0' && truncated != nullptr) *truncated = true;
    };

    append();
    if (node == json::json_node_type::value_part) {
        while (reader.read()) {
            json::json_node_type next = reader.node_type();
            if (next != json::json_node_type::value_part &&
                next != json::json_node_type::end_value_part) {
                return written > 0;
            }
            append();
            if (next == json::json_node_type::end_value_part) {
                break;
            }
        }
    }
    return written > 0;
}
