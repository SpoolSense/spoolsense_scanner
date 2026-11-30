#pragma once

#include <stddef.h>
#include <stdint.h>

struct NfcReaderPins {
    uint8_t rst, nss, busy, sck, mosi, miso;
};

enum class NfcReaderType { PN5180, PN532, RC522 };

// Before beginning explicitly pinned readers, prepare their common SPI bus
// and deselect every reader. All sets must describe the same SPI wires.
bool prepareNfcReaders(NfcReaderType type, const NfcReaderPins* readers, size_t count);

// Standalone default connections resolve the effective configuration at begin().
bool prepareDefaultNfcReader(NfcReaderType type, NfcReaderPins& pins);
