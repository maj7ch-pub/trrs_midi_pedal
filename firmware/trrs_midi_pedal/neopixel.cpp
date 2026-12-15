// SPDX-License-Identifier: MIT
//
// The bit-banging loop below is taken from CircuitPython's SAMD21
// neopixel_write (ports/atmel-samd/common-hal/neopixel_write/__init__.c),
// Copyright (c) 2016 Scott Shawcroft for Adafruit Industries, MIT licensed.
// It is cycle-counted for a 48 MHz Cortex-M0+.

#include "neopixel.h"

// Arguments arrive in r0..r3 and are only used by the assembly.
#define NP_ASM_ARG __attribute__((unused))
__attribute__((naked, noinline, aligned(16))) static void neopixelSendCore(
    NP_ASM_ARG volatile uint32_t *clraddr, NP_ASM_ARG uint32_t pinMask,
    NP_ASM_ARG const uint8_t *ptr, NP_ASM_ARG int numBytes) {
  asm volatile(
      "        push    {r4, r5, r6, lr};"
      "        add     r3, r2, r3;"
      "npLoopLoad:"
      "        ldrb r5, [r2, #0];"  // r5 := *ptr
      "        add  r2, #1;"        // ptr++
      "        movs    r4, #128;"   // bit mask 0x80
      "npLoopBit:"
      "        str r1, [r0, #4];"  // OUTSET: line high
      "        movs r6, #2; npD2: sub r6, #1; bne npD2;"  // ~250 ns (T0H, start of T1H)
      "        tst r4, r5;"
      "        bne npSkipClr;"
      "        str r1, [r0, #0];"  // OUTCLR for a 0 bit
      "npSkipClr:"
      "        movs r6, #7; npD0: sub r6, #1; bne npD0;"  // ~770 ns
      "        str r1, [r0, #0];"                         // OUTCLR
      "        asr     r4, r4, #1;"
      "        beq     npNextByte;"
      "        uxtb    r4, r4;"
      "        movs r6, #5; npD1: sub r6, #1; bne npD1;"  // ~500 ns
      "        b       npLoopBit;"
      "npNextByte:"
      "        movs r6, #1; npD3: sub r6, #1; bne npD3;"
      "        cmp r2, r3;"
      "        bcs npStop;"
      "        b npLoopLoad;"
      "npStop:"
      "        pop {r4, r5, r6, pc};"
      "");
}

void neopixelBegin() {
  pinMode(PIN_NEOPIXEL, OUTPUT);
  digitalWrite(PIN_NEOPIXEL, LOW);
  delayMicroseconds(300);  // reset/latch time
}

void neopixelShow(uint8_t r, uint8_t g, uint8_t b) {
  const uint8_t grb[3] = {g, r, b};
  PortGroup *port = &PORT->Group[g_APinDescription[PIN_NEOPIXEL].ulPort];
  uint32_t mask = 1UL << g_APinDescription[PIN_NEOPIXEL].ulPin;
  __disable_irq();
  neopixelSendCore(&port->OUTCLR.reg, mask, grb, sizeof(grb));
  __enable_irq();
}
