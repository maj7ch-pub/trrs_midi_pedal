// SPDX-License-Identifier: MIT
// SAMD21 internal flash: layout and row writes, shared by the settings store
// and the firmware updater.
#pragma once

#include <Arduino.h>

// SAMD21E18: 256 KB flash, 64-byte pages, 4 pages per 256-byte erase row.
// The UF2 bootloader occupies the first 8 KB; programs start at 0x2000.
const uint32_t FLASH_TOTAL = 0x40000;
const uint32_t FLASH_PAGE_BYTES = 64;
const uint32_t FLASH_ROW_BYTES = 256;
const uint32_t APP_START = 0x2000;
const uint32_t CONFIG_ADDR = FLASH_TOTAL - FLASH_ROW_BYTES;  // settings: the last row

// First address after the running program (its code plus initialised data).
uint32_t flashImageEnd();

// Erases the 256-byte row at addr (row-aligned, at or above APP_START) and
// writes 64 words into it.
void flashWriteRow(uint32_t addr, const uint32_t *words);

uint32_t crc32(const uint8_t *data, size_t len, uint32_t crc = 0);
