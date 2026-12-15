// SPDX-License-Identifier: MIT
#include "flash.h"

extern "C" uint32_t __etext, __data_start__, __data_end__;

uint32_t flashImageEnd() {
  return (uint32_t)&__etext + ((uint32_t)&__data_end__ - (uint32_t)&__data_start__);
}

static void nvmCommand(uint32_t cmd, uint32_t addr) {
  NVMCTRL->STATUS.reg = NVMCTRL_STATUS_MASK;  // clear sticky error flags
  NVMCTRL->ADDR.reg = addr / 2;               // ADDR is in 16-bit words
  NVMCTRL->CTRLA.reg = NVMCTRL_CTRLA_CMDEX_KEY | cmd;
  while (NVMCTRL->INTFLAG.bit.READY == 0) {
  }
}

void flashWriteRow(uint32_t addr, const uint32_t *words) {
  if (addr < APP_START || addr >= FLASH_TOTAL || addr % FLASH_ROW_BYTES) return;  // never the bootloader
  uint32_t ctrlb = NVMCTRL->CTRLB.reg;
  __disable_irq();
  NVMCTRL->CTRLB.reg = ctrlb | NVMCTRL_CTRLB_MANW;  // explicit page-write commands
  nvmCommand(NVMCTRL_CTRLA_CMD_ER, addr);
  for (uint32_t page = 0; page < FLASH_ROW_BYTES / FLASH_PAGE_BYTES; page++) {
    uint32_t pageAddr = addr + page * FLASH_PAGE_BYTES;
    nvmCommand(NVMCTRL_CTRLA_CMD_PBC, pageAddr);
    volatile uint32_t *dst = reinterpret_cast<volatile uint32_t *>(pageAddr);
    for (uint32_t w = 0; w < FLASH_PAGE_BYTES / 4; w++) dst[w] = words[page * (FLASH_PAGE_BYTES / 4) + w];
    nvmCommand(NVMCTRL_CTRLA_CMD_WP, pageAddr);
  }
  nvmCommand(NVMCTRL_CTRLA_CMD_INVALL, addr);  // drop stale cache lines
  NVMCTRL->CTRLB.reg = ctrlb;
  __enable_irq();
}

uint32_t crc32(const uint8_t *data, size_t len, uint32_t crc) {
  crc = ~crc;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (uint8_t b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xEDB88320 & (0 - (crc & 1)));
  }
  return ~crc;
}
