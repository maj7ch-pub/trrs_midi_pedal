// SPDX-License-Identifier: MIT
// Minimal driver for the Trinkey's single on-board NeoPixel (WS2812-style).
#pragma once

#include <Arduino.h>

void neopixelBegin();
void neopixelShow(uint8_t r, uint8_t g, uint8_t b);
