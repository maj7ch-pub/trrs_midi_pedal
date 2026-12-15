// SPDX-License-Identifier: MIT
#include "config.h"

#include <string.h>

#include "flash.h"

Config cfg;
const char *const INPUT_NAMES[NUM_INPUTS] = {"tip", "ring1", "ring2"};

static const uint32_t CONFIG_MAGIC = 0x50454454;  // arbitrary marker
static const uint16_t CONFIG_LAYOUT = 1;
static const uint32_t SAVE_DELAY_MS = 1500;

static_assert(sizeof(Config) <= FLASH_ROW_BYTES, "Config must fit in one flash row");

static bool dirty = false;
static uint32_t dirtySince = 0;

void configDefaults(Config &c) {
  memset(&c, 0, sizeof(c));
  c.magic = CONFIG_MAGIC;
  c.layout = CONFIG_LAYOUT;
  c.size = sizeof(Config);
  // Tip and ring 1 both default to sustain on channel 1: a mono (TS) pedal
  // lands on one of them depending on the plug/adapter, and the contact that
  // never moves stays silent. Ring 2 is grounded by TS/TRS plugs.
  const uint8_t defaultCc[NUM_INPUTS] = {64, 64, 67};
  const uint8_t defaultEnabled[NUM_INPUTS] = {1, 1, 0};
  for (uint8_t i = 0; i < NUM_INPUTS; i++) {
    InputConfig &in = c.in[i];
    in.enabled = defaultEnabled[i];
    in.channel = 1;
    in.cc = defaultCc[i];
    in.mode = MODE_AUTO;
    in.polarity = POL_AUTO;
    in.range = RANGE_AUTO;
    in.outLo = 0;
    in.outHi = 127;
    in.calMin = 0;
    in.calMax = 4095;
  }
  c.ledBrightness = 30;
  c.plugDetect = 1;
}

static uint32_t configCrc(const Config &c) {
  return crc32(reinterpret_cast<const uint8_t *>(&c), offsetof(Config, crc));
}

static bool configValid(const Config &c) {
  if (c.magic != CONFIG_MAGIC || c.layout != CONFIG_LAYOUT || c.size != sizeof(Config)) return false;
  if (c.crc != configCrc(c)) return false;
  for (uint8_t i = 0; i < NUM_INPUTS; i++) {
    const InputConfig &in = c.in[i];
    if (in.channel < 1 || in.channel > 16 || in.cc > 127 || in.mode > MODE_SWITCH ||
        in.polarity > POL_INVERTED || in.range > RANGE_CAL || in.outLo > 127 || in.outHi > 127 ||
        in.calMin > 4095 || in.calMax > 4095)
      return false;
  }
  return c.ledBrightness <= 100 && c.plugDetect <= 1;
}

bool configStorageAvailable() { return flashImageEnd() <= CONFIG_ADDR; }

void configLoad() {
  Config stored;
  memcpy(&stored, reinterpret_cast<const void *>(CONFIG_ADDR), sizeof(stored));
  if (configStorageAvailable() && configValid(stored)) {
    cfg = stored;
  } else {
    configDefaults(cfg);
  }
}

void configMarkDirty() {
  dirty = true;
  dirtySince = millis();
}

bool configSaveNow() {
  dirty = false;
  if (!configStorageAvailable()) return false;
  cfg.magic = CONFIG_MAGIC;
  cfg.layout = CONFIG_LAYOUT;
  cfg.size = sizeof(Config);
  cfg.crc = configCrc(cfg);
  if (memcmp(reinterpret_cast<const void *>(CONFIG_ADDR), &cfg, sizeof(cfg)) == 0) return true;

  static uint32_t row[FLASH_ROW_BYTES / 4];
  memset(row, 0xFF, sizeof(row));
  memcpy(row, &cfg, sizeof(cfg));
  flashWriteRow(CONFIG_ADDR, row);
  return memcmp(reinterpret_cast<const void *>(CONFIG_ADDR), &cfg, sizeof(cfg)) == 0;
}

void configTick() {
  if (dirty && millis() - dirtySince >= SAVE_DELAY_MS) configSaveNow();
}
