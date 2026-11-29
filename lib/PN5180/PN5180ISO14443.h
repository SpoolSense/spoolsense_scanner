// NAME: PN5180ISO14443.h
//
// DESC: ISO14443 protocol on NXP Semiconductors PN5180 module for Arduino.
//
// Copyright (c) 2019 by Dirk Carstensen. All rights reserved.
//
// This file is part of the PN5180 library for the Arduino environment.
//
// This library is free software; you can redistribute it and/or
// modify it under the terms of the GNU Lesser General Public
// License as published by the Free Software Foundation; either
// version 2.1 of the License, or (at your option) any later version.
//
// This library is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
// Lesser General Public License for more details.
//
// Source: https://github.com/ATrappmann/PN5180-Library
// Modified: added SCKpin/MISOpin/MOSIpin constructor parameters for ESP32 custom SPI wiring.
//
#ifndef PN5180ISO14443_H
#define PN5180ISO14443_H

#include "PN5180.h"

class PN5180ISO14443 : public PN5180 {

public:
  PN5180ISO14443(uint8_t SSpin, uint8_t BUSYpin, uint8_t RSTpin,
                 int8_t SCKpin=-1, int8_t MISOpin=-1, int8_t MOSIpin=-1);

private:
  uint16_t rxBytesReceived();
  // Polls the receive length until `expected` bytes have arrived or budgetUs has passed, and
  // returns the last length seen. A frame needs ~0.5-1.5 ms on air; a single read straight after
  // sendData() only worked while every SPI transaction took ~3 ms.
  uint16_t waitForRxBytes(uint16_t expected, uint32_t budgetUs);
public:
  // Diagnostics: how far the last activateTypeA() got (the step it was attempting when it
  // returned; 99 = completed) and the last receive length waitForRxBytes() saw.
  uint8_t activateStage = 0;
  uint16_t lastRxWaitLen = 0;
  // RX_STATUS as read by the last wait; bits 16-18 are the data-integrity / protocol / collision
  // error flags, which waitForRxBytes() treats as a failed reception.
  uint32_t lastRxStatus = 0;
private:
public:
  // Switch the field from another protocol to ISO14443A the way other PN5180 drivers do:
  // field off for >= 5.1 ms (cards fall back to idle), load the TypeA configuration, field on,
  // then a 5.1 ms guard time before the first command. activateTypeA() then loads the
  // configuration once more with the field on (see there).
  bool switchToTypeA();
  // Mifare TypeA
  uint8_t activateTypeA(uint8_t *buffer, uint8_t kind);
  bool mifareBlockRead(uint8_t blockno,uint8_t *buffer);
  // NTAG21x / Ultralight EV1 FAST_READ (0x3A): reads startPage..endPage (inclusive) in one
  // exchange into buffer ((endPage-startPage+1)*4 bytes, at most 100 pages; replies longer than
  // 71 pages came back cut off on the bench, so callers should ask for 64). Returns false on
  // NAK, timeout or short/garbled reply; the tag may need re-activation afterwards.
  bool ntagFastRead(uint8_t startPage, uint8_t endPage, uint8_t *buffer);
  // Why the last ntagFastRead() failed, for diagnostics: stage 1 = send failed, 2 = reply length
  // differs from expected (fastReadRxLen), 3 = general-error IRQ (fastReadIrq), 4 = readData failed.
  uint8_t fastReadFailStage = 0;
  uint16_t fastReadRxLen = 0;
  uint32_t fastReadIrq = 0;
  uint32_t fastReadRxStatus = 0;  // RX_STATUS of the failed attempt (error flags in bits 16-18)
  uint8_t mifareBlockWrite16(uint8_t blockno, uint8_t *buffer);
  bool mifareBlockWrite4(uint8_t pageno, const uint8_t *data);
  bool mifareHalt();
  bool mifareAuthenticate(uint8_t blockNo, uint8_t keyType, const uint8_t *key,
                          const uint8_t *uid, uint8_t uidLen);
  /*
   * Helper functions
   */
public:
  bool setupRF();
  uint8_t readCardSerial(uint8_t *buffer);
  bool isCardPresent();
};

#endif /* PN5180ISO14443_H */
