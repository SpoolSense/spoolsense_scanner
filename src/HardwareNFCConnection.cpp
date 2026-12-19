#include "HardwareNFCConnection.h"
#include "ConfigurationManager.h"
#include "LogBuffer.h"
#include <Arduino.h>
#include <cstring>
#include <esp_task_wdt.h>

// NTAG FAST_READ in readISO14443Pages. -DPN5180_FAST_READ=0 falls back to 4-page block reads
// (the pre-FAST_READ behavior), for A/B comparison on the bench.
#ifndef PN5180_FAST_READ
#define PN5180_FAST_READ 1
#endif

// NFCScanTask feeds the task watchdog once per scan-loop iteration, but a
// single iteration can legally grind for minutes when RF operations fail
// slowly (each BUSY/IRQ wait is bounded at 1-2s) across a multi-block read
// or write ladder — marginal coupling wedges the transceiver and every block
// burns seconds. Feed the watchdog per block so it catches true hangs, not
// slow RF failure grinds (task_wdt reboot loop, bench 2026-07-06). Harmless
// no-op (ESP_ERR_NOT_FOUND) when called from tasks not subscribed to the TWDT.
static inline void feedTaskWatchdog() {
    esp_task_wdt_reset();
}

// PN5180 ISO15693 NFC reader with ISO14443A fallback. Handles tag detection,
// multi-block read/write caching (prevents watchdog timeout), and RF state management.

// BUSY-handshake timeout sink (#293): the wedge lines are the only record of
// WHICH handshake stalled the bus, so mirror them into the web log ring — but
// rate-limited, because a dead reader re-wedges on every recovery cycle and
// would scroll everything else out of the 4KB ring. Serial keeps every line;
// the ring gets the first and every 20th, with a running count.
static void pn5180TimeoutToLogBuffer(const char* phase) {
    static uint32_t count = 0;
    count++;
    if (count % 20 == 1) {
        LogBuffer::getInstance().logPrintf("PN5180: TIMEOUT %s (occurrence %lu)\n",
                                           phase, (unsigned long)count);
    } else {
        Serial.printf("PN5180: TIMEOUT %s\n", phase);
    }
}

//#define ENABLE_NFC_DEBUG_LOGS

HardwareNFCConnection::HardwareNFCConnection() {
    memset(currentUid_, 0, sizeof(currentUid_));
    memset(&hal_, 0, sizeof(hal_));
}

HardwareNFCConnection::~HardwareNFCConnection() {
    delete nfc_;
    delete iso14443a_;
}

opt_error_t HardwareNFCConnection::halReadPage(void* ctx, uint8_t page, uint8_t* buffer) {
    feedTaskWatchdog();
    HardwareNFCConnection* self = static_cast<HardwareNFCConnection*>(ctx);

    // Batch read on first page request to avoid watchdog timeout: ICODE SLIX2 has a per-command
    // limit (exceeds at 78 pages), causing BUSY pin spin-wait cascades that together exceed the
    // 5-second FreeRTOS watchdog. Batches of 16 blocks (~30ms each) stay within tag limits
    // and complete in ~150ms total, vs 78 individual calls (~800ms) that trigger timeout.
    if (!self->readCacheValid_) {
        static constexpr uint8_t BATCH_SIZE = 16;
        for (uint8_t start = 0; start < READ_CACHE_PAGES; start += BATCH_SIZE) {
            uint8_t count = (start + BATCH_SIZE <= READ_CACHE_PAGES)
                                ? BATCH_SIZE
                                : (READ_CACHE_PAGES - start);
            ISO15693ErrorCode rc = self->nfc_->readMultipleBlocks(
                self->currentUid_, start, count,
                self->readCache_ + start * 4, 4);
            if (rc != ISO15693_EC_OK) {
                Serial.printf("HardwareNFC: readMultipleBlocks err=%d (%s) [block=%d]\n",
                              (int)rc, self->nfc_->strerror(rc), start);
                return OPT_ERR_NFC_READ;
            }
        }
        self->readCacheValid_ = true;
    }

    if (page >= READ_CACHE_PAGES) return OPT_ERR_NFC_READ;
    memcpy(buffer, self->readCache_ + page * 4, 4);
    return OPT_OK;
}

opt_error_t HardwareNFCConnection::halWritePage(void* ctx, uint8_t page, const uint8_t* data) {
    feedTaskWatchdog();
    HardwareNFCConnection* self = static_cast<HardwareNFCConnection*>(ctx);
    ISO15693ErrorCode err = self->nfc_->writeSingleBlock(self->currentUid_, page, const_cast<uint8_t*>(data), 4);
    if (err != ISO15693_EC_OK) {
        Serial.printf("HardwareNFC: writeSingleBlock failed on page %d: %s (0x%02X)\n",
                 page, self->nfc_->strerror(err), (int)err);
        vTaskDelay(pdMS_TO_TICKS(5));  // prevent task starvation on retry loop that fails fast
        return OPT_ERR_NFC_WRITE;
    }
    // SPI contention: PN5180 RF communication blocks when other tasks consume CPU; stagger
    // writes with 5ms yields to allow higher-priority tasks and RF recovery between blocks.
    vTaskDelay(pdMS_TO_TICKS(5));
    return OPT_OK;
}

void HardwareNFCConnection::getReaderInfo(char* buf, size_t len) const {
    if (buf && len > 0) {
        snprintf(buf, len, "PN5180 v%d.%d", fw_[1], fw_[0]);
    }
}

int HardwareNFCConnection::iso15693LastBlock(uint8_t neededBlocks) {
    if (!nfc_ || neededBlocks == 0) return -1;
    uint8_t buf[8];
    // 1 = block reads, 0 = the tag answered with an error (the block isn't
    // there), -1 = no usable answer (RF trouble): not evidence about the size
    auto probe = [&](uint8_t block) -> int {
        for (int attempt = 0; attempt < 2; attempt++) {
            ISO15693ErrorCode e = nfc_->readSingleBlock(currentUid_, block, buf, 4);
            if (e == ISO15693_EC_OK) return 1;
            if (e > ISO15693_EC_OK) return 0;
        }
        return -1;
    };
    const uint8_t last = neededBlocks - 1;
    int r = probe(last);
    if (r == 1) return last;
    if (r < 0) return -1;           // inconclusive: don't call a good tag too small
    if (probe(0) != 1) return -1;   // can't tell (not an ISO15693 tag in the field, or RF trouble)
    // Highest readable block below `last`: binary search, ~7 reads for 78 blocks
    uint8_t lo = 0, hi = last;      // lo readable, hi answered "not there"
    while (hi - lo > 1) {
        uint8_t mid = lo + (hi - lo) / 2;
        r = probe(mid);
        if (r < 0) return -1;
        if (r == 1) lo = mid; else hi = mid;
    }
    return lo;
}

bool HardwareNFCConnection::begin() {
    // Configure additional input pins for future use
    // Shared-SPI boards use explicit -1 sentinels for signals that are not
    // connected, preserving scarce GPIOs for the TFT control lines.
    if (PIN_PN5180_IRQ >= 0) pinMode(PIN_PN5180_IRQ, INPUT);
    if (PIN_PN5180_GPIO >= 0) pinMode(PIN_PN5180_GPIO, INPUT);
    if (PIN_PN5180_AUX >= 0) pinMode(PIN_PN5180_AUX, INPUT);

    // Runtime pin overrides (#201): board defaults unless remapped in config
    {
        auto& cfg = ConfigurationManager::getInstance();
        pinRst_  = cfg.getNfcPin(NfcPinId::Rst);
        pinNss_  = cfg.getNfcPin(NfcPinId::Nss);
        pinBusy_ = cfg.getNfcPin(NfcPinId::Busy);
        pinSck_  = cfg.getNfcPin(NfcPinId::Sck);
        pinMosi_ = cfg.getNfcPin(NfcPinId::Mosi);
        pinMiso_ = cfg.getNfcPin(NfcPinId::Miso);
    }

    nfc_ = new PN5180ISO15693(pinNss_, pinBusy_, pinRst_,
                               pinSck_, pinMiso_, pinMosi_);
    iso14443a_ = new PN5180ISO14443(pinNss_, pinBusy_, pinRst_,
                                    pinSck_, pinMiso_, pinMosi_);

    // Boot lines go through LogBuffer (Serial + web /logs ring) so a reader
    // that dies in the field can be diagnosed without a USB cable (#293).
    auto& logBuf = LogBuffer::getInstance();
    logBuf.logPrintf("HardwareNFCConnection: Starting PN5180...\n");
    logBuf.logPrintf("HardwareNFCConnection: Pins — NSS=%d BUSY=%d RST=%d SCK=%d MISO=%d MOSI=%d\n",
                  pinNss_, pinBusy_, pinRst_,
                  pinSck_, pinMiso_, pinMosi_);
    // Bench diagnostics: confirms whether a PN5180_SPI_HZ build-flag override
    // reached this image. "Requested" because Arduino-ESP32 derives a hardware
    // divider from this — e.g. 7 MHz actually runs at ~6.67 MHz on the wire.
    logBuf.logPrintf("HardwareNFCConnection: PN5180 requested SPI clock %lu Hz\n",
                  (unsigned long)PN5180_SPI_HZ);
    PN5180::setTimeoutLogSink(pn5180TimeoutToLogBuffer);
    nfc_->begin();
    iso14443a_->begin();
    logBuf.logPrintf("HardwareNFCConnection: SPI begin done, resetting...\n");
    logBuf.logPrintf("HardwareNFCConnection: BUSY pin=%d before reset\n", digitalRead(pinBusy_));

    // Manual reset with timeout: PN5180::reset() library call has no timeout, blocking on hung chips
    digitalWrite(pinRst_, LOW);
    delay(10);
    digitalWrite(pinRst_, HIGH);
    logBuf.logPrintf("HardwareNFCConnection: RST pin released, waiting for boot...\n");

    // BUSY signal indicates RF subsystem boot state; timeout detects dead/unreliable chips
    unsigned long start = millis();
    bool busyLow = true;
    while (digitalRead(pinBusy_) == HIGH) {
        if (millis() - start > 2000) {
            logBuf.logPrintf("HardwareNFCConnection: TIMEOUT waiting for BUSY LOW after reset!\n");
            busyLow = false;
            break;
        }
        delay(1);
    }
    if (busyLow) {
        logBuf.logPrintf("HardwareNFCConnection: BUSY went LOW after %lums\n", millis() - start);
    }
    // BUSY reads low right after RST is released (0 ms), before the chip can take a command.
    // Let it boot first: the first SPI command used to rely on slow NSS delays to get through.
    delay(PN5180_BOOT_WAIT_MS);

    // IDLE_IRQ_STAT (bit 2) confirms RF initialization complete; without it, transceive fails
    start = millis();
    uint32_t irqStatus = 0;
    bool idleIrq = true;
    while (0 == (irqStatus & (1 << 2))) {
        nfc_->readRegister(IRQ_STATUS, &irqStatus);
        if (millis() - start > 2000) {
            logBuf.logPrintf("HardwareNFCConnection: TIMEOUT waiting for IDLE IRQ! IRQ=0x%08lX\n", irqStatus);
            idleIrq = false;
            break;
        }
        delay(1);
    }
    if (idleIrq) {
        logBuf.logPrintf("HardwareNFCConnection: IDLE IRQ after %lums, IRQ=0x%08lX\n", millis() - start, irqStatus);
    }
    nfc_->clearIRQStatus(0xffffffff);  // clear IDLE_IRQ and all pending flags before transceive
    logBuf.logPrintf("HardwareNFCConnection: Reset complete\n");

    // Firmware version stored at EEPROM address; used for debugging and feature detection
    uint8_t firmwareVersion[2];
    if (nfc_->readEEprom(PN5180_FIRMWARE_VERSION, firmwareVersion, 2)) {
        fw_[0] = firmwareVersion[0];
        fw_[1] = firmwareVersion[1];
        pn5180Ready_ = true;
        logBuf.logPrintf("HardwareNFCConnection: PN5180 firmware: %d.%d\n",
                      firmwareVersion[1], firmwareVersion[0]);
    } else {
        logBuf.logPrintf("HardwareNFCConnection: Failed to read PN5180 firmware version\n");
    }

    // Load RF config enables ISO15693 field; failure here is terminal
    if (!nfc_->setupRF()) {
        logBuf.logPrintf("HardwareNFCConnection: Failed to setup RF\n");
        return false;
    }

    // HAL interface bridges between openprinttag library and PN5180 driver
    hal_.read_page = halReadPage;
    hal_.write_page = halWritePage;
    hal_.is_present = nullptr;  // unused for ISO15693 tags
    hal_.user_ctx = this;

    logBuf.logPrintf("HardwareNFCConnection: Initialized successfully\n");
    return true;
}

void HardwareNFCConnection::reset() {
    if (nfc_) {
        nfc_->reset();
    }
}

bool HardwareNFCConnection::hardwareReset() {
    if (!nfc_) return false;

    Serial.println("HardwareNFC: hardwareReset() - toggling RST pin");

    // Toggle RST pin to force full hardware reset
    digitalWrite(pinRst_, LOW);
    delay(10);
    digitalWrite(pinRst_, HIGH);
    PN5180::clearBusWedged();  // fresh chip — release the fail-fast latch

    // Wait for BUSY to go LOW with timeout
    unsigned long start = millis();
    while (digitalRead(pinBusy_) == HIGH) {
        if (millis() - start > 2000) {
            Serial.println("HardwareNFC: hardwareReset TIMEOUT waiting for BUSY LOW");
            return false;
        }
        delay(1);
    }
    delay(PN5180_BOOT_WAIT_MS);  // same settle wait as begin(): BUSY low is not "booted"

    // Wait for IDLE IRQ with timeout
    start = millis();
    uint32_t irqStatus = 0;
    while (0 == (irqStatus & IDLE_IRQ_STAT)) {
        nfc_->readRegister(IRQ_STATUS, &irqStatus);
        if (millis() - start > 2000) {
            Serial.printf("HardwareNFC: hardwareReset TIMEOUT waiting for IDLE IRQ, IRQ=0x%08lX\n", irqStatus);
            return false;
        }
        delay(1);
    }
    nfc_->clearIRQStatus(0xffffffff);

    // Re-setup RF
    return setupRF();
}

bool HardwareNFCConnection::setupRF() {
    if (!nfc_) return false;

    // RF reconfiguration sequence: turn off field to clear stale state from previous protocol
    // (matters when switching between ISO15693 and ISO14443A detection loops)
    if (!nfc_->setRF_off()) return false;
    const uint32_t rfOffAt = micros();

    // SYSTEM_CONFIG bits [2:0] control state machine: mask to 000 = Idle/StopCom (safe state)
    if (!nfc_->writeRegisterWithAndMask(SYSTEM_CONFIG, 0xfffffff8)) return false;

    // Clear all pending IRQs before loading new RF config to avoid false triggers
    if (!nfc_->clearIRQStatus(0xffffffff)) return false;

    // Config 0x0d/0x8d = ISO15693 (15.4kHz tuning); returns false on comms failure only
    if (!nfc_->loadRFConfig(0x0d, 0x8d)) return false;

    // Keep the field off >= 5.1 ms so tags drop back to their idle state (5 ms is too
    // short per jef-sure/esp32-component-pn5180). The per-poll chip reset used to
    // provide this; the shortened SPI delays no longer guarantee it by themselves.
    while ((uint32_t)(micros() - rfOffAt) < 5100) {
        delayMicroseconds(100);
    }
    if (!nfc_->setRF_on()) return false;

    // Set SYSTEM_CONFIG bits [2:0] to 011 = Transceive mode (required for tag reads/writes)
    nfc_->writeRegisterWithOrMask(SYSTEM_CONFIG, 0x00000003);

    return true;
}

bool HardwareNFCConnection::detectTag(uint8_t* uid, uint8_t* uidLength) {
    tagSessionActive_ = false;  // clear on every detect cycle
    if (!nfc_) {
        Serial.println("HardwareNFC: detectTag() called but nfc_ is null!");
        return false;
    }

    ISO15693ErrorCode err = nfc_->getInventory(uid);
    if (err == ISO15693_EC_OK) {
        // All-zero UID = tag RF-powered but not booted; reject to avoid double-reads during activation
        bool allZero = true;
        for (int i = 0; i < 8; i++) {
            if (uid[i] != 0) { allZero = false; break; }
        }
        if (allZero) return false;

        *uidLength = 8;  // ISO15693 spec: 8-byte UID
        return true;
    }

    // Fallback to ISO14443A for 4-byte and 7-byte tags (NTAG, MIFARE, etc.)
    // Dual-protocol scanner allows PN5180 (ISO15693) + PN532 (ISO14443A only) to coexist
    if (iso14443a_ && iso14443a_->switchToTypeA()) {
        // The ISO15693 inventory above ran with the ISO15693 configuration. Moving to ISO14443A
        // cycles the field (off >= 5.1 ms, load config, on, 5.1 ms guard), as other PN5180
        // drivers do. activateTypeA() reloads the config with the field on (needed for MIFARE Classic).
        // activateTypeA populates response: [0..1]=ATQA, [2]=SAK, [3..9]=UID (4, 7, or 10 bytes)
        uint8_t response[10] = {0};
        uint8_t uidLen = iso14443a_->activateTypeA(response, 1);
#if defined(NFC_TIMING_LOG) && NFC_TIMING_LOG
        {   // Log only when the stage or receive length changes, so an empty reader stays quiet
            static uint8_t lastStage = 0xFF;
            static uint16_t lastLen = 0xFFFF;
            static uint8_t lastErr = 0xFF;
            const uint8_t err = (uint8_t)((iso14443a_->lastRxStatus >> 16) & 0x7);  // RX_STATUS bits 16-18
            if (iso14443a_->activateStage != lastStage || iso14443a_->lastRxWaitLen != lastLen || err != lastErr) {
                lastStage = iso14443a_->activateStage;
                lastLen = iso14443a_->lastRxWaitLen;
                lastErr = err;
                LogBuffer::getInstance().logPrintf("PN5180: activate stage=%u rxwait=%u rxerr=%u uidLen=%u\n",
                                                   lastStage, lastLen, err, uidLen);
            }
        }
#endif
        if (uidLen >= 4) {
            // Reject spurious activations: ATQA/SAK all 0xFF or UID all 0x00 or 0xFF (transceiver noise)
            if ((response[0] == 0xFF && response[1] == 0xFF) ||
                (response[3] == 0x00 && response[4] == 0x00 && response[5] == 0x00 && response[6] == 0x00) ||
                (response[3] == 0xFF && response[4] == 0xFF && response[5] == 0xFF && response[6] == 0xFF)) {
                iso14443a_->mifareHalt();
            } else {
                // Store ATQA/SAK for tag classification (used to distinguish NTAG/MIFARE/etc)
                lastATQA_ = (response[0] << 8) | response[1];
                lastSAK_ = response[2];
                memcpy(uid, response + 3, uidLen);
                *uidLength = uidLen;

                // Capture GET_VERSION while tag is active (before halt kills the session).
                // SAK 0x00 = NTAG/Ultralight family; MIFARE Classic doesn't support GET_VERSION.
                lastVersionValid_ = false;
                if (lastSAK_ == 0x00) {
                    uint8_t cmd = 0x60;
                    if (iso14443a_->sendData(&cmd, 1, 0x00)) {
                        uint32_t rxStatus;
                        uint16_t rxLen = 0;
                        for (int i = 0; i < 10; i++) {
                            delay(1);
                            iso14443a_->readRegister(RX_STATUS, &rxStatus);
                            rxLen = rxStatus & 0x000001ff;
                            if (rxLen >= 8) break;
                        }
                        if (rxLen >= 8 && iso14443a_->readData(8, lastVersion_)) {
                            lastVersionValid_ = true;
                        }
                    }
                }

                // GET_VERSION answering means NTAG21x / Ultralight EV1, which support FAST_READ.
                fastReadOk_ = lastVersionValid_;

                // Don't halt — keep tag active for subsequent page reads.
                // readISO14443Pages will skip re-activation when tagSessionActive_ is set.
                tagSessionActive_ = true;
                return true;
            }
        }
    }

    // Rate-limit errors: getInventory fails every poll when no tag present; log only 1 in 200
    static uint32_t errCount = 0;
    errCount++;
    if (errCount % 200 == 1) {
        Serial.printf("HardwareNFC: getInventory err=%d (%s) [count=%lu]\n",
                      (int)err, nfc_->strerror(err), errCount);
    }
    return false;
}

void HardwareNFCConnection::endTagSession() {
    if (tagSessionActive_ && iso14443a_) {
        iso14443a_->mifareHalt();
        tagSessionActive_ = false;
    }
}

uint16_t HardwareNFCConnection::readISO14443Pages(uint8_t startPage, uint8_t pageCount,
                                                    uint8_t* buffer, uint16_t bufferSize, bool keepSession) {
    if (!iso14443a_ || pageCount == 0 || buffer == nullptr) return 0;

    uint16_t totalBytes = pageCount * 4;
    if (totalBytes > bufferSize) return 0;

    if (tagSessionActive_) {
        // Tag already active from detectTag — skip redundant setupRF + activateTypeA
    } else {
        // Tag was halted or this is a standalone read — must re-activate
        iso14443a_->setupRF();
        uint8_t response[10] = {0};
        uint8_t uidLen = iso14443a_->activateTypeA(response, 1);
        if (uidLen < 4) {
            Serial.println("HardwareNFC: readISO14443Pages - tag reactivation failed");
            return 0;
        }
    }

    extern volatile uint32_t g_nfcScanPhasePage;

    // NTAG21x FAST_READ: one exchange per up-to-64 pages instead of one per 4 pages. Each PN5180
    // exchange costs ~8 SPI transactions, so this is the bulk of the read time. On any failure,
    // fall back to block reads for this tag (after re-activating it, as the failed command may
    // have dropped it out of the active state).
    // Keep chunks at 64 pages: on the bench (ESP32-S3, PN5180 FW 3.5, NTAG215/216) replies were
    // complete up to 71 pages, and every request for 72 or more stopped at 284 bytes.
    if (PN5180_FAST_READ && fastReadOk_ && pageCount > 4) {
        bool fastOk = true;
        for (int page = startPage; page < startPage + pageCount && fastOk; ) {
            feedTaskWatchdog();
            g_nfcScanPhasePage = page;
            int n = startPage + pageCount - page;
            if (n > 64) n = 64;
            fastOk = iso14443a_->ntagFastRead((uint8_t)page, (uint8_t)(page + n - 1),
                                              buffer + (page - startPage) * 4);
            if (fastOk) page += n;
        }
        if (fastOk) {
            if (!keepSession) {
                iso14443a_->mifareHalt();
                tagSessionActive_ = false;
            }
            return totalBytes;
        }
        fastReadOk_ = false;
        LogBuffer::getInstance().logPrintf(
            "PN5180: FAST_READ failed (stage=%u, rx=%u bytes, irq=0x%08lX, rxstatus=0x%08lX, pages %d-%d), using block reads for this tag\n",
            iso14443a_->fastReadFailStage, iso14443a_->fastReadRxLen,
            (unsigned long)iso14443a_->fastReadIrq, (unsigned long)iso14443a_->fastReadRxStatus,
            (int)startPage, (int)(startPage + pageCount - 1));
        // A tag that took the command but whose reply we rejected is still ACTIVE and ignores
        // WUPA, so cycle the field: that returns it to idle.
        uint8_t response[10] = {0};
        uint8_t uidLen = 0;
        if (iso14443a_->switchToTypeA())
            uidLen = iso14443a_->activateTypeA(response, 1);
        if (uidLen < 4) {
            LogBuffer::getInstance().logPrintf("PN5180: tag reactivation after FAST_READ failed\n");
            tagSessionActive_ = false;
            return 0;
        }
        // The tag may have been swapped meanwhile: only go on with the one we were reading.
        if (uidLen != currentUidLen_ || memcmp(response + 3, currentUid_, uidLen) != 0) {
            LogBuffer::getInstance().logPrintf("PN5180: a different tag answered after FAST_READ failed\n");
            tagSessionActive_ = false;
            return 0;
        }
        tagSessionActive_ = true;
    }

    // mifareBlockRead reads 16 bytes (4 pages) per call; read in 4-page chunks starting from startPage
    uint16_t bytesRead = 0;
    for (uint8_t page = startPage; page < startPage + pageCount; page += 4) {
        feedTaskWatchdog();
        g_nfcScanPhasePage = page;
        uint8_t block[16] = {0};
        if (!iso14443a_->mifareBlockRead(page, block)) {
            Serial.printf("HardwareNFC: readISO14443Pages - read failed at page %d\n", page);
            iso14443a_->mifareHalt();
            tagSessionActive_ = false;
            return bytesRead;  // partial read acceptable; caller can retry
        }

        // Compute pages in this block: fewer than 4 on last iteration
        uint8_t pagesInBlock = 4;
        uint8_t remaining = (startPage + pageCount) - page;
        if (remaining < 4) pagesInBlock = remaining;

        uint16_t copyBytes = pagesInBlock * 4;
        if (bytesRead + copyBytes > bufferSize) copyBytes = bufferSize - bytesRead;  // buffer bounds check
        memcpy(buffer + bytesRead, block, copyBytes);
        bytesRead += copyBytes;
    }

    if (!keepSession) {
        iso14443a_->mifareHalt();
        tagSessionActive_ = false;
    }
    return bytesRead;
}

bool HardwareNFCConnection::writeISO14443Pages(uint8_t startPage, uint8_t pageCount,
                                                 const uint8_t* data, uint16_t dataLen) {
    if (!iso14443a_ || pageCount == 0 || data == nullptr) return false;

    uint16_t totalBytes = pageCount * 4;
    if (dataLen < totalBytes) return false;

    uint8_t response[10] = {0};
    uint8_t uidLen = 0;

    if (!tagSessionActive_) {
        // Tag was halted — must reactivate before writing
        iso14443a_->setupRF();
        uidLen = iso14443a_->activateTypeA(response, 1);
        if (uidLen < 4) {
            Serial.println("HardwareNFC: writeISO14443Pages - tag reactivation failed");
            return false;
        }
        tagSessionActive_ = true;
    }

    // Write per-page with retry: ISO14443A tags lose activation after errors; retry with re-activate
    unsigned long writeStart = millis();
    int retryCount = 0;
    for (uint8_t i = 0; i < pageCount; i++) {
        feedTaskWatchdog();
        uint8_t page = startPage + i;
        bool pageOk = iso14443a_->mifareBlockWrite4(page, data + (i * 4));

        if (!pageOk) {
            // A tag that NAKed from RF noise is still ACTIVE — a plain resend
            // usually recovers in ~5ms. Only tear the session down (halt +
            // re-activate) if the resend also fails; the teardown costs 15+ms
            // of RF churn at exactly the moment coupling is marginal.
            retryCount++;
            Serial.printf("HardwareNFC: writeISO14443Pages - resend for page %d\n", page);
            delay(5);  // let the field settle before retrying
            pageOk = iso14443a_->mifareBlockWrite4(page, data + (i * 4));

            for (int retry = 0; retry < 2 && !pageOk; retry++) {
                retryCount++;
                Serial.printf("HardwareNFC: writeISO14443Pages - retry %d for page %d\n", retry + 1, page);
                iso14443a_->mifareHalt();
                tagSessionActive_ = false;
                delay(10);  // RF settle time before re-activate
                iso14443a_->setupRF();
                uidLen = iso14443a_->activateTypeA(response, 1);
                if (uidLen < 4) {
                    Serial.printf("HardwareNFC: writeISO14443Pages - re-activation failed on retry %d\n", retry + 1);
                    continue;
                }
                tagSessionActive_ = true;
                pageOk = iso14443a_->mifareBlockWrite4(page, data + (i * 4));
            }

            if (!pageOk) {
                unsigned long elapsed = millis() - writeStart;
                Serial.printf("HardwareNFC: writeISO14443Pages - FAILED at page %d after retries (%lums, %d retries total)\n",
                              page, elapsed, retryCount);
                iso14443a_->mifareHalt();
                tagSessionActive_ = false;
                return false;  // total write failure; clean exit for caller to retry entire sequence
            }
        }
    }

    unsigned long elapsed = millis() - writeStart;
    if (!iso14443a_->mifareHalt()) {
        Serial.println("HardwareNFC: writeISO14443Pages - halt failed after write, readback verification will decide");
    }
    tagSessionActive_ = false;  // readers/writers must reactivate (readback verify relies on this)
    Serial.printf("HardwareNFC: writeISO14443Pages - wrote %d pages starting at page %d (%lums, %d retries)\n",
                  pageCount, startPage, elapsed, retryCount);
    return true;
}

void HardwareNFCConnection::setCurrentUid(const uint8_t* uid, uint8_t length) {
    currentUidLen_ = length < 8 ? length : 8;
    memcpy(currentUid_, uid, currentUidLen_);
    readCacheValid_ = false;  // new tag invalidates cached page reads
}

opt_nfc_hal_t* HardwareNFCConnection::getHal() {
    return &hal_;
}

bool HardwareNFCConnection::getDiagnosticSnapshot(ReaderDiagnostics& out) {
    memset(&out, 0, sizeof(out));
    getReaderInfo(out.reader_name, sizeof(out.reader_name));
    out.initialized = pn5180Ready_;
    out.fw_major = fw_[1];
    out.fw_minor = fw_[0];
    out.has_registers = true;
    out.bus_wedged = PN5180::isBusWedged();
    // A wedged bus fails every transaction fast — its register values are
    // meaningless, so only sample them when the bus is live.
    if (nfc_ && !out.bus_wedged) {
        uint32_t irq = 0, rf = 0, sys = 0;
        nfc_->readRegister(IRQ_STATUS, &irq);
        nfc_->readRegister(RF_STATUS, &rf);
        nfc_->readRegister(SYSTEM_STATUS, &sys);
        out.irq_status = irq;
        out.rf_status = rf;
        out.system_status = sys;
    }
    return true;
}

void HardwareNFCConnection::logDiagnostics() {
    if (!nfc_) {
        Serial.println("HardwareNFC DIAG: nfc_ is null!");
        return;
    }

    uint32_t irqStatus, rfStatus, sysStatus;
    nfc_->readRegister(IRQ_STATUS, &irqStatus);
    nfc_->readRegister(RF_STATUS, &rfStatus);
    nfc_->readRegister(SYSTEM_STATUS, &sysStatus);

    uint8_t transceiverState = (rfStatus >> 24) & 0x07;
    bool rfFieldOn = (rfStatus & RF_STATUS_TX_RF_ON);
    bool extFieldDet = (rfStatus & RF_STATUS_RF_DET);

    #ifdef ENABLE_NFC_DEBUG_LOGS

        Serial.printf("HardwareNFC DIAG: IRQ=0x%08lX RF=0x%08lX SYS=0x%08lX\n",
                    irqStatus, rfStatus, sysStatus);
        Serial.printf("HardwareNFC DIAG: RF_field=%s ext_field=%s transceiver=%u\n",
                    rfFieldOn ? "ON" : "OFF",
                    extFieldDet ? "YES" : "NO",
                    transceiverState);

        // Step-by-step RF activation test to verify state machine sequencing
        Serial.println("HardwareNFC DIAG: --- RF activation test ---");

    #endif

    // Verify RF state transitions through init sequence (matches begin/setupRF logic)
    nfc_->reset();
    nfc_->readRegister(RF_STATUS, &rfStatus);

    #ifdef ENABLE_NFC_DEBUG_LOGS
        Serial.printf("HardwareNFC DIAG: After reset: RF=0x%08lX field=%s\n",
                    rfStatus, (rfStatus & RF_STATUS_TX_RF_ON) ? "ON" : "OFF");
    #endif

    nfc_->loadRFConfig(0x0d, 0x8d);  // ISO15693 tuning
    nfc_->readRegister(RF_STATUS, &rfStatus);

    #ifdef ENABLE_NFC_DEBUG_LOGS
        Serial.printf("HardwareNFC DIAG: After loadRFConfig: RF=0x%08lX field=%s\n",
                    rfStatus, (rfStatus & RF_STATUS_TX_RF_ON) ? "ON" : "OFF");
    #endif

    nfc_->setRF_on();
    nfc_->readRegister(RF_STATUS, &rfStatus);
    nfc_->readRegister(IRQ_STATUS, &irqStatus);

    #ifdef ENABLE_NFC_DEBUG_LOGS
        Serial.printf("HardwareNFC DIAG: After setRF_on: RF=0x%08lX IRQ=0x%08lX field=%s\n",
                    rfStatus, irqStatus, (rfStatus & RF_STATUS_TX_RF_ON) ? "ON" : "OFF");
    #endif

    delay(50);  // RF field stabilization
    nfc_->readRegister(RF_STATUS, &rfStatus);

    #ifdef ENABLE_NFC_DEBUG_LOGS
        Serial.printf("HardwareNFC DIAG: After 50ms wait: RF=0x%08lX field=%s\n",
                    rfStatus, (rfStatus & RF_STATUS_TX_RF_ON) ? "ON" : "OFF");
    #endif

    // Transition to Transceive state (bits [2:0] = 011)
    nfc_->writeRegisterWithAndMask(SYSTEM_CONFIG, 0xfffffff8);
    nfc_->readRegister(RF_STATUS, &rfStatus);

    #ifdef ENABLE_NFC_DEBUG_LOGS
        Serial.printf("HardwareNFC DIAG: After Idle cmd: RF=0x%08lX field=%s\n",
                    rfStatus, (rfStatus & RF_STATUS_TX_RF_ON) ? "ON" : "OFF");
    #endif

    nfc_->writeRegisterWithOrMask(SYSTEM_CONFIG, 0x00000003);
    nfc_->readRegister(RF_STATUS, &rfStatus);

    #ifdef ENABLE_NFC_DEBUG_LOGS
        Serial.printf("HardwareNFC DIAG: After Transceive cmd: RF=0x%08lX field=%s\n",
                    rfStatus, (rfStatus & RF_STATUS_TX_RF_ON) ? "ON" : "OFF");

        Serial.println("HardwareNFC DIAG: --- end test ---");
    #endif
}

bool HardwareNFCConnection::mifareAuthenticate(uint8_t blockNo, uint8_t keyType, const uint8_t* key) {
    if (!iso14443a_) return false;
    const bool ok = iso14443a_->mifareAuthenticate(blockNo, keyType, key, currentUid_, 4);
    if (!ok) {
        // Put the chip's status byte in the web log (0xFF = the SPI exchange itself failed).
        // 0x02 means the tag did not answer. A MIFARE tag also stays silent on a wrong key, so
        // that value does not tell a wrong key from an RF problem.
        LogBuffer::getInstance().logPrintf("PN5180: MFC auth block %u failed (status=0x%02X, spi=%s, uid=%02X%02X%02X%02X)\n",
            blockNo, iso14443a_->mfcLastResponse, iso14443a_->mfcLastTransceiveOk ? "ok" : "fail",
            currentUid_[0], currentUid_[1], currentUid_[2], currentUid_[3]);
    }
    return ok;
}

bool HardwareNFCConnection::mifareClassicRead(uint8_t blockNo, uint8_t* buffer) {
    if (!iso14443a_) return false;
    return iso14443a_->mifareBlockRead(blockNo, buffer);
}

bool HardwareNFCConnection::ntagGetVersion(uint8_t* versionOut) {
    // Returns cached version from detectTag() — GET_VERSION must be sent while the tag
    // is in ACTIVE state (after SELECT, before HALT). Can't send it here because the
    // tag is already halted by the time classifyTag() runs.
    if (!versionOut || !lastVersionValid_) return false;
    memcpy(versionOut, lastVersion_, 8);
    return true;
}
