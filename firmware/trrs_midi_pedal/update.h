// SPDX-License-Identifier: MIT
// Firmware self-update, so the settings page can install firmware without the
// UF2 bootloader (whose USB drive the OS would mount, and complain about when
// it disappears).
//
// The new program arrives in 256-byte chunks and is stored in the free flash
// above the running program. Once it is complete and its checksum matches, a
// routine running from RAM copies it over the running program and restarts the
// board. The bootloader (first 8 KB) and the settings row are never written.
// If power is lost during the copy, the board starts in its bootloader instead
// (the program's first row is erased first and written last).
#pragma once

#include <Arduino.h>

const uint32_t UPDATE_CHUNK_BYTES = 256;

// Each returns nullptr on success, or an error message.
const char *updateBegin(uint32_t size, uint32_t crc);
const char *updateData(uint32_t offset, const char *base64);
// Verifies the image; on success updateApplyDue() turns true a moment later,
// which leaves time for the reply to reach the host.
const char *updateFinish();
void updateAbort();

const char *updateStateName();  // "idle", "receiving" or "verified"
uint32_t updateNext();          // offset of the next chunk expected
uint32_t updateSize();          // size of the image being received
uint32_t updateCapacity();      // largest image that fits
bool updateApplyDue();

// Copies the verified image into place and restarts the board; returns only if
// no verified image is waiting. Detach USB before calling it.
void updateApply();
