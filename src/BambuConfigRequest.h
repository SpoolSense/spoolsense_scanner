#ifndef BAMBU_CONFIG_REQUEST_H
#define BAMBU_CONFIG_REQUEST_H

#include <ArduinoJson.h>

#include "BambuConfigRules.h"

// BambuConfigRequest — the body of POST /api/bambu/config, read strictly
// (issue #387). A save replaces the stored host and serial, so a body the
// scanner only half understands must be refused, never filled in with
// defaults: an array, or "enabled":"true", used to read as "link off, host
// and serial empty" and wiped a working setup with a success answer.
//
//   enabled      required  true, false, 0 or 1
//   host         required  string, may be empty while the link is off
//   serial       required  string, may be empty while the link is off
//   access_code  optional  string; absent or empty keeps the stored code
//   skip_check   optional  true or false; true saves without asking the printer

struct BambuConfigRequest {
    bool enabled;
    bool skipCheck;
    BambuConfigRules::UpdateFields fields;
};

// Why the body is refused, or nullptr with out filled in. storedCode says
// whether an access code is already saved (see BambuConfigRules::updateError).
inline const char* readBambuConfigRequest(JsonVariantConst body, bool storedCode,
                                          BambuConfigRequest& out) {
    if (!body.is<JsonObjectConst>()) {
        return "Request body must be a JSON object";
    }

    JsonVariantConst enabled = body["enabled"];
    if (enabled.is<bool>()) {
        out.enabled = enabled.as<bool>();
    } else if (enabled.is<int>() && (enabled.as<int>() == 0 || enabled.as<int>() == 1)) {
        out.enabled = enabled.as<int>() == 1;
    } else {
        return "enabled is required and must be true, false, 0 or 1";
    }

    JsonVariantConst host = body["host"];
    if (!host.is<JsonString>()) {
        return "host is required and must be a string";
    }
    JsonVariantConst serial = body["serial"];
    if (!serial.is<JsonString>()) {
        return "serial is required and must be a string";
    }
    JsonVariantConst accessCode = body["access_code"];
    if (!accessCode.isUnbound() && !accessCode.is<JsonString>()) {
        return "access_code must be a string";
    }
    JsonVariantConst skipCheck = body["skip_check"];
    if (!skipCheck.isUnbound() && !skipCheck.is<bool>()) {
        return "skip_check must be true or false";
    }
    out.skipCheck = skipCheck.as<bool>();

    // With their real lengths: a JSON string may carry a NUL inside it.
    const JsonString hostText = host.as<JsonString>();
    const JsonString serialText = serial.as<JsonString>();
    const JsonString codeText = accessCode.as<JsonString>();
    return BambuConfigRules::readUpdate(out.enabled,
                                        {hostText.c_str(), hostText.size()},
                                        {serialText.c_str(), serialText.size()},
                                        {codeText.c_str(), codeText.size()},
                                        storedCode, out.fields);
}

#endif  // BAMBU_CONFIG_REQUEST_H
