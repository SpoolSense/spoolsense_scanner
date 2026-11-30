#include "NfcReaderPins.h"
#include "BoardPins.h"
#include "ConfigurationManager.h"
#include "NfcSpiBus.h"
#include "SharedSPIBus.h"

bool prepareNfcReaders(NfcReaderType type, const NfcReaderPins* readers, size_t count) {
    if (!readers || !count) return false;
    const auto& first = readers[0];
#if defined(BOARD_SHARED_SPI)
    SharedSPIBus::Guard guard;
    if (!guard) return false;
    // SharedSPIBus::begin handles the first reader and the TFT under this lock.
    const size_t firstUnprepared = 1;
#else
    const size_t firstUnprepared = 0;
#endif
    for (size_t i = firstUnprepared; i < count; ++i) {
        pinMode(readers[i].nss, OUTPUT);
        digitalWrite(readers[i].nss, HIGH);
    }
#if defined(BOARD_SHARED_SPI)
    return SharedSPIBus::begin(first.sck, first.miso, first.mosi, first.nss, PIN_TFT_CS);
#else
    SPIClass& bus = type == NfcReaderType::PN532 ? SPI : nfcSpiBus();
    return bus.begin(first.sck, first.miso, first.mosi,
                     type == NfcReaderType::PN5180 ? -1 : first.nss);
#endif
}

bool prepareDefaultNfcReader(NfcReaderType type, NfcReaderPins& pins) {
    auto& cfg = ConfigurationManager::getInstance();
    pins = {cfg.getNfcPin(NfcPinId::Rst), cfg.getNfcPin(NfcPinId::Nss),
            cfg.getNfcPin(NfcPinId::Busy), cfg.getNfcPin(NfcPinId::Sck),
            cfg.getNfcPin(NfcPinId::Mosi), cfg.getNfcPin(NfcPinId::Miso)};
    // Legacy single-reader board wiring only. Explicit readers do not own
    // these unused inputs (S3-Zero GPIO10/12 can be other readers' selects).
    if (type == NfcReaderType::PN5180) {
        if (PIN_PN5180_IRQ >= 0) pinMode(PIN_PN5180_IRQ, INPUT);
        if (PIN_PN5180_GPIO >= 0) pinMode(PIN_PN5180_GPIO, INPUT);
        if (PIN_PN5180_AUX >= 0) pinMode(PIN_PN5180_AUX, INPUT);
    }
    return prepareNfcReaders(type, &pins, 1);
}
