// NAME: PN5180ISO14443.cpp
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
// #define DEBUG 1

#include <Arduino.h>
#include "PN5180ISO14443.h"
#include <PN5180.h>
#include "Debug.h"

PN5180ISO14443::PN5180ISO14443(uint8_t SSpin, uint8_t BUSYpin, uint8_t RSTpin,
                               int8_t SCKpin, int8_t MISOpin, int8_t MOSIpin)
              : PN5180(SSpin, BUSYpin, RSTpin, SCKpin, MISOpin, MOSIpin) {
}

bool PN5180ISO14443::setupRF() {
  PN5180DEBUG(F("Loading RF-Configuration...\n"));
  if (loadRFConfig(0x00, 0x80)) {  // ISO14443 parameters
    PN5180DEBUG(F("done.\n"));
  }
  else return false;

  PN5180DEBUG(F("Turning ON RF field...\n"));
  if (setRF_on()) {
    PN5180DEBUG(F("done.\n"));
  }
  else return false;

  return true;
}

// RX_STATUS error flags (PN5180 datasheet; same layout in other drivers): bit 16 data integrity
// (parity/CRC), bit 17 protocol error, bit 18 collision detected.
static const uint32_t RX_STATUS_ERROR_MASK = (1UL << 16) | (1UL << 17) | (1UL << 18);

uint16_t PN5180ISO14443::rxBytesReceived() {
	uint32_t rxStatus;
	uint16_t len = 0;
	readRegister(RX_STATUS, &rxStatus);
	lastRxStatus = rxStatus;
	// Lower 9 bits has length
	len = (uint16_t)(rxStatus & 0x000001ff);
	return len;
}

bool PN5180ISO14443::switchToTypeA() {
	if (!setRF_off())
	  return false;
	const uint32_t offAt = micros();
	// Idle state and clean IRQs while the field is down, as setupRF() does for ISO15693.
	if (!writeRegisterWithAndMask(SYSTEM_CONFIG, 0xfffffff8))
	  return false;
	if (!clearIRQStatus(0xffffffff))
	  return false;
	if (!loadRFConfig(0x00, 0x80))  // ISO14443A 106 kbit/s
	  return false;
	while ((uint32_t)(micros() - offAt) < 5100)
	  delayMicroseconds(100);
	if (!setRF_on())
	  return false;
	// Cards need the field on for a few ms before their first command.
	const uint32_t onAt = micros();
	while ((uint32_t)(micros() - onAt) < 5100)
	  delayMicroseconds(100);
	return true;
}

uint16_t PN5180ISO14443::waitForRxBytes(uint16_t /*expected*/, uint32_t budgetUs) {
	// Wait on the RX interrupt, not on the length register: RX_STATUS keeps the previous frame's
	// length until a new frame arrives (seen: a stale 5 from the UID reply ended the wait for the
	// 1-byte SAK at once). sendData() clears the IRQs before it transmits, so RX_IRQ here means a
	// reply to this command, and only then is the length meaningful.
	const uint32_t start = micros();
	for (;;) {
		const uint32_t irq = getIRQStatus();
		if (irq & GENERAL_ERROR_IRQ_STAT)
		  break;
		if (irq & RX_IRQ_STAT) {
			lastRxWaitLen = rxBytesReceived();
#if PN5180_RX_ERROR_CHECK
			// A reply the receiver itself flags as damaged (parity/CRC, protocol, collision) is
			// not trusted even when the byte count looks right. lastRxStatus keeps the flags.
			if (lastRxStatus & RX_STATUS_ERROR_MASK) {
				lastRxWaitLen = 0;
				return 0;
			}
#endif
			return lastRxWaitLen;
		}
		const uint32_t elapsed = (uint32_t)(micros() - start);
		if (elapsed >= budgetUs)
		  break;
		if (elapsed > 2000)
		  delay(1);  // long waits (FAST_READ): stop hammering the SPI bus
	}
	lastRxWaitLen = 0;
	return 0;
}
/*
* buffer : must be 10 byte array
* buffer[0-1] is ATQA
* buffer[2] is sak
* buffer[3..6] is 4 byte UID
* buffer[7..9] is remaining 3 bytes of UID for 7 Byte UID tags
* kind : 0  we send REQA, 1 we send WUPA
*
* return value: the uid length:
* -	zero if no tag was recognized
* -	single Size UID (4 byte)
* -	double Size UID (7 byte)
* -	triple Size UID (10 byte) - not yet supported
*/
uint8_t PN5180ISO14443::activateTypeA(uint8_t *buffer, uint8_t kind) {
	uint8_t cmd[7];
	uint8_t uidLength = 0;
	// Load standard TypeA protocol
	activateStage = 1;
	// Always reload, with the field on and the tag in it, even right after switchToTypeA().
	// Skipping this reload as redundant made MIFARE Classic (Bambu) authentication and block
	// reads fail on about 1 in 3 attempts (bench, ESP32-S3 + PN5180 FW 3.5); with it they read
	// every time, as in the original driver.
	if (!loadRFConfig(0x0, 0x80))
	  return 0;

	// OFF Crypto
	activateStage = 2;
	if (!writeRegisterWithAndMask(SYSTEM_CONFIG, 0xFFFFFFBF))
	  return 0;
	// Clear RX CRC
	if (!writeRegisterWithAndMask(CRC_RX_CONFIG, 0xFFFFFFFE))
	  return 0;
	// Clear TX CRC
	if (!writeRegisterWithAndMask(CRC_TX_CONFIG, 0xFFFFFFFE))
	  return 0;
	//Send REQA/WUPA, 7 bits in last byte
	cmd[0] = (kind == 0) ? 0x26 : 0x52;
	activateStage = 3;
	if (!sendData(cmd, 1, 0x07))
	  return 0;
	activateStage = 4;
	// No ATQA (exactly 2 bytes) means no tag answered: stop here instead of reading garbage and
	// running anti-collision on it, which cost ~10 SPI transactions on every empty poll. The
	// transmit/reply is long finished: each transaction takes milliseconds, the frame ~0.3 ms.
	if (waitForRxBytes(2, 2000) != 2)
	  return 0;
	// READ 2 bytes ATQA into  buffer
	activateStage = 5;
	if (!readData(2, buffer))
	  return 0;
	//Send Anti collision 1, 8 bits in last byte
	cmd[0] = 0x93;
	cmd[1] = 0x20;
	activateStage = 6;
	if (!sendData(cmd, 2, 0x00))
	  return 0;
	activateStage = 7;
	// Only read what actually arrived: READ_DATA without a preceding reception is invalid (the
	// datasheet raises an exception) and returns stale bytes. Tags moving in or out of the
	// field are exactly when a reply goes missing. 4 UID bytes + BCC = 5.
	if (waitForRxBytes(5, 3000) != 5)
	  return 0;
	//Read 5 bytes, we will store at offset 2 for later usage
	activateStage = 8;
	if (!readData(5, cmd+2))
	  return 0;
	// ISO14443-3: the 5th byte is the BCC, the XOR of the 4 before it. A mismatch means the
	// response was corrupted on the way (truncated/FF-filled/bit-flipped), so reject it.
	activateStage = 9;
	if ((uint8_t)(cmd[2] ^ cmd[3] ^ cmd[4] ^ cmd[5]) != cmd[6])
	  return 0;
	//Enable RX CRC calculation
	if (!writeRegisterWithOrMask(CRC_RX_CONFIG, 0x01))
	  return 0;
	//Enable TX CRC calculation
	if (!writeRegisterWithOrMask(CRC_TX_CONFIG, 0x01))
	  return 0;
	//Send Select anti collision 1, the remaining bytes are already in offset 2 onwards
	cmd[0] = 0x93;
	cmd[1] = 0x70;
	activateStage = 10;
	if (!sendData(cmd, 7, 0x00))
	  return 0;
	activateStage = 11;
	// No SAK (1 byte) means the SELECT was not answered. Without this check a stale buffer
	// reads as SAK 0x00 ("UID complete") and the cascade tag + 3 UID bytes became a 4-byte UID
	// (seen: UID=8853AE8D for the 7-byte tag 53AE8D4D740001).
	if (waitForRxBytes(1, 3000) != 1)
	  return 0;
	//Read 1 byte SAK into buffer[2]
	activateStage = 12;
	if (!readData(1, buffer+2))
	  return 0;
	activateStage = 13;
	// Check if the tag is 4 Byte UID or 7 byte UID and requires anti collision 2
	// If Bit 3 is 0 it is 4 Byte UID
	if ((buffer[2] & 0x04) == 0) {
		// 0x88 is the cascade tag; a single-size UID never starts with it (ISO14443-3).
		if (cmd[2] == 0x88)
		  return 0;
		// Take first 4 bytes of anti collision as UID store at offset 3 onwards. job done
		for (int i = 0; i < 4; i++) buffer[3+i] = cmd[2 + i];
		uidLength = 4; activateStage = 99;
	}
	else {
		// Take First 3 bytes of UID, Ignore first byte 88(CT)
		if (cmd[2] != 0x88)
		  return 0;
		for (int i = 0; i < 3; i++) buffer[3+i] = cmd[3 + i];
		// Clear RX CRC
		if (!writeRegisterWithAndMask(CRC_RX_CONFIG, 0xFFFFFFFE))
	      return 0;
		// Clear TX CRC
		if (!writeRegisterWithAndMask(CRC_TX_CONFIG, 0xFFFFFFFE))
	      return 0;
		// Do anti collision 2
			activateStage = 20;
		cmd[0] = 0x95;
		cmd[1] = 0x20;
		if (!sendData(cmd, 2, 0x00))
	      return 0;
		if (waitForRxBytes(5, 3000) != 5)
	      return 0;
		//Read 5 bytes. we will store at offset 2 for later use
		if (!readData(5, cmd+2))
	      return 0;
		// Same BCC check as level 1; this is where "53AE8DFFFFFFFF" style partial UIDs came from.
		if ((uint8_t)(cmd[2] ^ cmd[3] ^ cmd[4] ^ cmd[5]) != cmd[6])
	      return 0;
		// first 4 bytes belongs to last 4 UID bytes, we keep it.
		for (int i = 0; i < 4; i++) {
		  buffer[6 + i] = cmd[2+i];
		}
		//Enable RX CRC calculation
		if (!writeRegisterWithOrMask(CRC_RX_CONFIG, 0x01))
	      return 0;
		//Enable TX CRC calculation
		if (!writeRegisterWithOrMask(CRC_TX_CONFIG, 0x01))
	      return 0;
		//Send Select anti collision 2
			activateStage = 23;
		cmd[0] = 0x95;
		cmd[1] = 0x70;
		if (!sendData(cmd, 7, 0x00))
	      return 0;
		if (waitForRxBytes(1, 3000) != 1)
	      return 0;
		//Read 1 byte SAK into buffer[2]
		if (!readData(1, buffer + 2))
	      return 0;
		uidLength = 7; activateStage = 99;
	}
    return uidLength;
}

bool PN5180ISO14443::mifareBlockRead(uint8_t blockno, uint8_t *buffer) {
	bool success = false;
	uint16_t len;
	uint8_t cmd[2];
	// Send mifare command 30,blockno
	cmd[0] = 0x30;
	cmd[1] = blockno;
	if (!sendData(cmd, 2, 0x00))
	  return false;
	//Check if we have received any data from the tag: wait for this command's own reply (RX
	// interrupt) instead of a fixed 5 ms and a length that may still be the previous block's.
	len = waitForRxBytes(16, 15000);
	if (len == 16) {
		// Receiver flagged a protocol/parameter error — the 16 bytes may be
		// garbage even though a length was reported. Fail the block instead
		// of parsing corruption (#111).
		if (getIRQStatus() & GENERAL_ERROR_IRQ_STAT) {
			Serial.println("PN5180: mifareBlockRead GENERAL_ERROR — discarding block");
			return false;
		}
		// READ 16 bytes into  buffer
		if (readData(16, buffer))
		  success = true;
	}
	return success;
}


bool PN5180ISO14443::ntagFastRead(uint8_t startPage, uint8_t endPage, uint8_t *buffer) {
	if (endPage < startPage || buffer == nullptr)
	  return false;
	const uint16_t expected = (uint16_t)(endPage - startPage + 1) * 4;
	if (expected > 400)  // PN5180 receive buffer is 508 bytes; keep headroom
	  return false;

	fastReadFailStage = 0;
	fastReadRxLen = 0;
	fastReadIrq = 0;
	uint8_t cmd[3] = { 0x3A, startPage, endPage };
	if (!sendData(cmd, 3, 0x00)) {
	  fastReadFailStage = 1;
	  return false;
	}

	// Wait for the reply's RX interrupt (a fresh one: sendData() cleared the IRQs), then compare
	// the length. 106 kbit/s is ~0.1 ms per byte, so allow 20 ms plus 0.125 ms per byte. A NAK is
	// a 4-bit reply and never reaches `expected`.
	const uint16_t len = waitForRxBytes(expected, 20000UL + (uint32_t)expected * 125UL);
	fastReadRxLen = len;
	fastReadRxStatus = lastRxStatus;
	if (len != expected) {
	  fastReadFailStage = 2;
	  return false;
	}
	fastReadIrq = getIRQStatus();
	if (fastReadIrq & GENERAL_ERROR_IRQ_STAT) {
	  fastReadFailStage = 3;
	  return false;
	}
	if (readData(expected, buffer) == nullptr) {
	  fastReadFailStage = 4;
	  return false;
	}
	return true;
}

uint8_t PN5180ISO14443::mifareBlockWrite16(uint8_t blockno, uint8_t *buffer) {
	uint8_t cmd[2];
	// Clear RX CRC
	writeRegisterWithAndMask(CRC_RX_CONFIG, 0xFFFFFFFE);

	// Mifare write part 1
	cmd[0] = 0xA0;
	cmd[1] = blockno;
	sendData(cmd, 2, 0x00);
	readData(1, cmd);

	// Mifare write part 2
	sendData(buffer,16, 0x00);
	delay(10);

	// Read ACK/NAK
	readData(1, cmd);

	//Enable RX CRC calculation
	writeRegisterWithOrMask(CRC_RX_CONFIG, 0x1);
	return cmd[0];
}

bool PN5180ISO14443::mifareBlockWrite4(uint8_t pageno, const uint8_t *data) {
	// NTAG WRITE command (0xA2) — writes exactly 4 bytes to one page
	uint8_t cmd[6];
	cmd[0] = 0xA2;
	cmd[1] = pageno;
	cmd[2] = data[0];
	cmd[3] = data[1];
	cmd[4] = data[2];
	cmd[5] = data[3];

	// Clear RX CRC (ACK is only 4 bits, no CRC)
	writeRegisterWithAndMask(CRC_RX_CONFIG, 0xFFFFFFFE);

	if (!sendData(cmd, 6, 0x00)) {
		Serial.printf("PN5180: mifareBlockWrite4 page %d sendData failed\n", pageno);
		writeRegisterWithOrMask(CRC_RX_CONFIG, 0x1);
		return false;
	}

	// Wait for THIS write's ACK (max ~15ms): the RX interrupt, which sendData() cleared before it
	// transmitted. NTAG write time: typ 3.5ms, max 4.5ms at full field — may be slower at weak
	// coupling. Do not poll RX_STATUS for "length >= 1": it keeps the previous frame's length, so
	// after the first page the previous page's ACK ended the wait at once and the next page was
	// written while the tag was still programming (verify mismatch + rewrite on every write).
	uint32_t rxStatus = 0;
	uint16_t rxLen = 0;
	const uint32_t ackDeadline = millis() + 15;
	for (;;) {
		if (getIRQStatus() & RX_IRQ_STAT) {
			readRegister(RX_STATUS, &rxStatus);
			rxLen = rxStatus & RX_BYTES_RECEIVED_MASK;
			break;
		}
		if ((int32_t)(millis() - ackDeadline) >= 0) {
			readRegister(RX_STATUS, &rxStatus);  // only for the "no response" message below
			break;
		}
		delay(1);
	}

	uint8_t ack = 0;
	if (rxLen >= 1) {
		readData(1, &ack);
	} else {
		Serial.printf("PN5180: mifareBlockWrite4 page %d no response (RX_STATUS=0x%08lX)\n",
		              pageno, (unsigned long)rxStatus);
	}

	// Re-enable RX CRC
	writeRegisterWithOrMask(CRC_RX_CONFIG, 0x1);

	// Return transceiver to Idle so the next sendData finds WaitTransmit state
	writeRegisterWithAndMask(SYSTEM_CONFIG, 0xfffffff8);

	// The ACK is a 4-bit response (0xA) delivered in the low nibble; the upper
	// nibble is undefined. Exact-matching the full byte misclassified real ACKs
	// (e.g. 0x2A) as NAKs and triggered destructive retries of successful writes.
	bool acked = (rxLen >= 1) && ((ack & 0x0F) == 0x0A);
	if (!acked) {
		Serial.printf("PN5180: mifareBlockWrite4 page %d NAK/bad ACK=0x%02X (rxLen=%d)\n", pageno, ack, rxLen);
	}

	return acked;
}

bool PN5180ISO14443::mifareHalt() {
	uint8_t cmd[2];
	//mifare Halt
	cmd[0] = 0x50;
	cmd[1] = 0x00;
	bool ok = sendData(cmd, 2, 0x00);
	// BUSY low only completes the host command; wait for HLTA to finish on air before Idle.
	const uint32_t txDeadline = millis() + 10;
	while (ok) {
		const uint32_t irq = getIRQStatus();
		if (irq & GENERAL_ERROR_IRQ_STAT) { ok = false; break; }
		if (irq & TX_IRQ_STAT) break;
		if ((int32_t)(millis() - txDeadline) >= 0) { ok = false; break; }
		delay(1);
	}
	// HLTA never gets a response, so the transceiver parks in WaitReceive.
	// Abort back to Idle and clear IRQs — loadRFConfig during an active
	// transceive is illegal and wedges the state machine (sendData then fails
	// with state=3, and re-activation fails until the RF field is cycled).
	// Always run the cleanup, even when the halt itself failed.
	const bool idle = writeRegisterWithAndMask(SYSTEM_CONFIG, 0xfffffff8);
	const bool cleared = clearIRQStatus(0xffffffff);
	return ok && idle && cleared;
}

bool PN5180ISO14443::mifareAuthenticate(uint8_t blockNo, uint8_t keyType, const uint8_t *key,
                                        const uint8_t *uid, uint8_t uidLen) {
	if (uidLen < 4) return false;
	// MIFARE Classic auth uses last 4 bytes of UID (matters for 7-byte UIDs)
	return mfcAuthenticate(key, keyType, blockNo, uid + (uidLen - 4));
}

uint8_t PN5180ISO14443::readCardSerial(uint8_t *buffer) {

    uint8_t response[10];
	uint8_t uidLength;
	// Always return 10 bytes
    // Offset 0..1 is ATQA
    // Offset 2 is SAK.
    // UID 4 bytes : offset 3 to 6 is UID, offset 7 to 9 to Zero
    // UID 7 bytes : offset 3 to 9 is UID
    for (int i = 0; i < 10; i++) response[i] = 0;
    uidLength = activateTypeA(response, 1);
	if ((response[0] == 0xFF) && (response[1] == 0xFF))
	  return 0;
	// check for valid uid
	if ((response[3] == 0x00) && (response[4] == 0x00) && (response[5] == 0x00) && (response[6] == 0x00))
	  return 0;
	if ((response[3] == 0xFF) && (response[4] == 0xFF) && (response[5] == 0xFF) && (response[6] == 0xFF))
	  return 0;
    for (int i = 0; i < 7; i++) buffer[i] = response[i+3];
	mifareHalt();
	return uidLength;
}

bool PN5180ISO14443::isCardPresent() {
    uint8_t buffer[10];
	return (readCardSerial(buffer) >=4);
}
