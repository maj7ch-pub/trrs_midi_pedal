// SPDX-License-Identifier: MIT
#include "update.h"

#include <stdio.h>
#include <string.h>

#include "flash.h"

namespace {

// The UF2 bootloader stays in bootloader mode after a reset when it finds
// DBL_TAP_MAGIC in the last word of RAM, and waits 500 ms for a second reset
// press unless it finds QUICK_BOOT there (uf2-samdx1, inc/uf2.h).
volatile uint32_t *const DOUBLE_TAP_WORD = reinterpret_cast<volatile uint32_t *>(0x20007FFC);
const uint32_t DOUBLE_TAP_QUICK_BOOT = 0xf02669ef;
const uint32_t RAM_START = 0x20000000;
const uint32_t RAM_END = 0x20008000;
const uint32_t APPLY_DELAY_MS = 200;  // lets the "verified" reply reach the host

enum State : uint8_t { IDLE, RECEIVING, VERIFIED };
const char *const STATE_NAMES[] = {"idle", "receiving", "verified"};

State state = IDLE;
uint32_t imageSize = 0;
uint32_t imageCrc = 0;
uint32_t nextOffset = 0;
uint32_t verifiedAt = 0;
uint32_t chunk[UPDATE_CHUNK_BYTES / 4];
uint32_t firstRow[FLASH_ROW_BYTES / 4];  // RAM copy: the copy may overwrite the staged one
char message[64];

uint32_t stageBase() { return (flashImageEnd() + FLASH_ROW_BYTES - 1) & ~(FLASH_ROW_BYTES - 1); }

int base64Value(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

// Returns the number of bytes decoded, or -1 on bad input or overflow.
int decodeBase64(const char *s, uint8_t *out, size_t max) {
  size_t n = 0;
  uint32_t acc = 0;
  int bits = 0;
  for (; *s && *s != '='; s++) {
    int v = base64Value(*s);
    if (v < 0) return -1;
    acc = ((acc << 6) | (uint32_t)v) & 0xFFFFFF;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      if (n >= max) return -1;
      out[n++] = (uint8_t)(acc >> bits);
    }
  }
  return (int)n;
}

// A program linked for this board starts with its initial stack pointer (in
// RAM) and its reset handler (a Thumb address inside the image).
const char *checkVectors(const uint32_t *words, uint32_t size) {
  uint32_t sp = words[0];
  uint32_t reset = words[1];
  if (sp <= RAM_START || sp > RAM_END || (sp & 3) || !(reset & 1) || reset < APP_START ||
      reset >= APP_START + size) {
    return "not a program for this board";
  }
  return nullptr;
}

// --- Runs from RAM: the flash it executes from would be overwritten ---------------
// Everything below is inlined into copyAndRestart, which calls nothing in flash.
// The linker script copies every ".data*" input section to RAM at start-up; the
// name avoids the ".data." prefix, which the assembler reserves for writable data.

#define RAMFUNC __attribute__((noinline, long_call, noreturn, section(".data_ramfunc")))

inline __attribute__((always_inline)) void ramNvm(uint32_t cmd, uint32_t addr) {
  NVMCTRL->STATUS.reg = NVMCTRL_STATUS_MASK;
  NVMCTRL->ADDR.reg = addr >> 1;
  NVMCTRL->CTRLA.reg = NVMCTRL_CTRLA_CMDEX_KEY | cmd;
  while (NVMCTRL->INTFLAG.bit.READY == 0) {
  }
}

inline __attribute__((always_inline)) void ramWriteRow(uint32_t addr, const volatile uint32_t *src) {
  ramNvm(NVMCTRL_CTRLA_CMD_ER, addr);
  for (uint32_t page = 0; page < FLASH_ROW_BYTES / FLASH_PAGE_BYTES; page++) {
    uint32_t pageAddr = addr + page * FLASH_PAGE_BYTES;
    ramNvm(NVMCTRL_CTRLA_CMD_PBC, pageAddr);
    volatile uint32_t *dst = reinterpret_cast<volatile uint32_t *>(pageAddr);
    for (uint32_t w = 0; w < FLASH_PAGE_BYTES / 4; w++) dst[w] = src[page * (FLASH_PAGE_BYTES / 4) + w];
    ramNvm(NVMCTRL_CTRLA_CMD_WP, pageAddr);
  }
}

RAMFUNC void copyAndRestart(uint32_t source, uint32_t size) {
  NVMCTRL->CTRLB.reg |= NVMCTRL_CTRLB_MANW;
  // Erase the first row now and write it last: until the copy is complete the
  // bootloader sees no valid program and stays in charge after a power cut.
  ramNvm(NVMCTRL_CTRLA_CMD_ER, APP_START);
  uint32_t rows = (size + FLASH_ROW_BYTES - 1) / FLASH_ROW_BYTES;
  // Forward order: the target lies below the source, so every source row is
  // read before a target row can overwrite it (except row 0, kept in RAM).
  for (uint32_t r = 1; r < rows; r++) {
    ramWriteRow(APP_START + r * FLASH_ROW_BYTES,
                reinterpret_cast<const volatile uint32_t *>(source + r * FLASH_ROW_BYTES));
  }
  ramWriteRow(APP_START, firstRow);
  *DOUBLE_TAP_WORD = DOUBLE_TAP_QUICK_BOOT;  // start the new program at once
  __DSB();
  SCB->AIRCR = (0x5FAUL << SCB_AIRCR_VECTKEY_Pos) | SCB_AIRCR_SYSRESETREQ_Msk;
  __DSB();
  for (;;) {
  }
}

}  // namespace

uint32_t updateCapacity() { return CONFIG_ADDR - stageBase(); }
const char *updateStateName() { return STATE_NAMES[state]; }
uint32_t updateNext() { return nextOffset; }
uint32_t updateSize() { return imageSize; }
bool updateApplyDue() { return state == VERIFIED && millis() - verifiedAt >= APPLY_DELAY_MS; }

void updateAbort() {
  state = IDLE;
  imageSize = imageCrc = nextOffset = 0;
}

const char *updateBegin(uint32_t size, uint32_t crc) {
  updateAbort();
  if (size < 8) return "image too small";
  if (size > updateCapacity()) {
    snprintf(message, sizeof(message), "image too large (at most %lu bytes)", (unsigned long)updateCapacity());
    return message;
  }
  state = RECEIVING;
  imageSize = size;
  imageCrc = crc;
  return nullptr;
}

const char *updateData(uint32_t offset, const char *base64) {
  if (state != RECEIVING) return "no update in progress";
  if (offset != nextOffset) {
    snprintf(message, sizeof(message), "expected offset %lu", (unsigned long)nextOffset);
    return message;
  }
  memset(chunk, 0xFF, sizeof(chunk));
  int n = decodeBase64(base64, reinterpret_cast<uint8_t *>(chunk), sizeof(chunk));
  uint32_t expected = min(UPDATE_CHUNK_BYTES, imageSize - offset);
  if (n < 0 || (uint32_t)n != expected) {
    snprintf(message, sizeof(message), "chunk must be %lu bytes of base64", (unsigned long)expected);
    return message;
  }
  if (offset == 0) {
    const char *err = checkVectors(chunk, imageSize);
    if (err) {
      updateAbort();
      return err;
    }
  }
  uint32_t addr = stageBase() + offset;
  flashWriteRow(addr, chunk);
  if (memcmp(reinterpret_cast<const void *>(addr), chunk, sizeof(chunk)) != 0) {
    updateAbort();
    return "flash write failed";
  }
  nextOffset += (uint32_t)n;
  return nullptr;
}

const char *updateFinish() {
  if (state != RECEIVING || nextOffset != imageSize) return "image incomplete";
  const uint8_t *staged = reinterpret_cast<const uint8_t *>(stageBase());
  if (crc32(staged, imageSize) != imageCrc) {
    updateAbort();
    return "checksum mismatch";
  }
  const char *err = checkVectors(reinterpret_cast<const uint32_t *>(staged), imageSize);
  if (err) {
    updateAbort();
    return err;
  }
  memcpy(firstRow, staged, sizeof(firstRow));
  state = VERIFIED;
  verifiedAt = millis();
  return nullptr;
}

void updateApply() {
  if (state != VERIFIED) return;
  uint32_t source = stageBase();
  __disable_irq();
  copyAndRestart(source, imageSize);
}
