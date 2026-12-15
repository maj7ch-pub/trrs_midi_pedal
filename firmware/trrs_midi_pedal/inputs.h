// SPDX-License-Identifier: MIT
// Reading the TRRS contacts and turning them into MIDI CC values.
#pragma once

#include <Arduino.h>

#include "config.h"

// Live per-input state, exposed for the monitor stream.
struct InputStatus {
  uint16_t raw;       // filtered ADC reading, 0..4095 (4095 = open contact)
  int16_t position;   // pedal travel in permille after dead zones, 0..1000
  int16_t sent;       // last CC value sent, -1 if none yet
  int8_t direction;   // -1 pressing lowers the reading, +1 raises it, 0 unknown yet
  bool continuous;    // auto mode has classified the pedal as continuous
  bool calibrating;
  uint16_t calLo, calHi;  // extremes seen during the running calibration
};

// Sends one Control Change; returns false if the USB buffer is full.
typedef bool (*CcSender)(uint8_t channel, uint8_t cc, uint8_t value);

void inputsBegin(CcSender sender);
// Run once per millisecond.
void inputsTick();
bool inputsPlugPresent();
void inputsStatus(uint8_t index, InputStatus &out);

// Call after changing cfg.in[index]. Settings that change how travel is
// interpreted restart the input as if the plug was re-inserted.
void inputsConfigChanged(uint8_t index, bool restart);
// Release any held values (e.g. before the routing of an input changes).
void inputsRelease(uint8_t index);
// Re-send every input's current value (e.g. after USB re-enumeration).
void inputsResend();

void inputsCalibrationStart(uint8_t index);
// Stores the calibrated range in cfg; returns false if the pedal hardly moved.
bool inputsCalibrationStop(uint8_t index);
void inputsCalibrationCancel(uint8_t index);
