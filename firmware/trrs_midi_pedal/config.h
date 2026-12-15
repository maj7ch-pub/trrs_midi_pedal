// SPDX-License-Identifier: MIT
// Persistent configuration: per-input MIDI settings, stored in the last flash
// row so it survives firmware updates.
#pragma once

#include <Arduino.h>

#define FW_VERSION "0.2.0"
#define NUM_INPUTS 3

// The three TRRS contacts that can carry a pedal signal. The sleeve is ground.
enum InputId : uint8_t { IN_TIP = 0, IN_RING1 = 1, IN_RING2 = 2 };

// How the contact's travel is turned into CC values.
enum Mode : uint8_t {
  MODE_AUTO = 0,        // behaves as a switch until the pedal lingers half-way
  MODE_CONTINUOUS = 1,  // 0..127 proportional to travel
  MODE_SWITCH = 2,      // only the low and high values, debounced
};

// Which direction of the raw reading means "pressed".
enum Polarity : uint8_t {
  POL_AUTO = 0,      // whatever the pedal does at plug-in/power-up is "released"
  POL_NORMAL = 1,    // pressing pulls the contact towards ground (normally-open switch)
  POL_INVERTED = 2,  // pressing lets the contact rise (normally-closed switch)
};

// Where the travel end points come from.
enum Range : uint8_t {
  RANGE_AUTO = 0,  // learned from the extremes seen since plug-in
  RANGE_CAL = 1,   // calibrated end points stored in calMin / calMax
};

struct InputConfig {
  uint8_t enabled;   // 0 or 1
  uint8_t channel;   // MIDI channel 1..16
  uint8_t cc;        // controller number 0..127
  uint8_t mode;      // Mode
  uint8_t polarity;  // Polarity
  uint8_t range;     // Range
  uint8_t outLo;     // value sent when released, 0..127
  uint8_t outHi;     // value sent when fully pressed, 0..127
  uint16_t calMin;   // calibrated raw ADC end points, 0..4095
  uint16_t calMax;
};

struct Config {
  uint32_t magic;
  uint16_t layout;  // bump when the struct layout changes
  uint16_t size;
  InputConfig in[NUM_INPUTS];
  uint8_t ledBrightness;  // status LED brightness, 0 (off) .. 100 %
  uint8_t plugDetect;     // 1: only send while a plug is detected in the jack
  uint8_t reserved[2];
  uint32_t crc;
};

extern Config cfg;
extern const char *const INPUT_NAMES[NUM_INPUTS];

void configDefaults(Config &c);
void configLoad();
// Call after changing cfg; the change is written to flash shortly afterwards.
void configMarkDirty();
// Writes pending changes once the configuration has been stable for a moment.
void configTick();
bool configSaveNow();
// True when settings can be stored (the program does not overlap the config row).
bool configStorageAvailable();
