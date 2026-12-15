// SPDX-License-Identifier: MIT
//
// TRRS MIDI Pedal - turns an Adafruit TRRS Trinkey (SAMD21) into a USB-MIDI
// interface for sustain/expression pedals. Every TRRS contact (tip, ring 1,
// ring 2) is an input that sends a configurable MIDI CC on a configurable
// channel. Settings are changed from the web page in /web (via MIDI SysEx)
// or from the USB serial console, and are kept in flash.

#include <Adafruit_TinyUSB.h>

#include "config.h"
#include "inputs.h"
#include "neopixel.h"
#include "protocol.h"
#include "update.h"

static const char *const DEVICE_NAME = "TRRS MIDI Pedal";

// SysEx framing: F0 7D 'T' 'P' <protocol version> <ASCII text> F7.
// 0x7D is the MIDI manufacturer ID reserved for non-commercial use.
static const uint8_t SYSEX_HEADER[] = {0x7D, 'T', 'P', 0x01};
static const uint32_t SYSEX_SEND_TIMEOUT_MS = 200;

Adafruit_USBD_MIDI usbMidi;

// --- MIDI output ---------------------------------------------------------------

static bool sendControlChange(uint8_t channel, uint8_t cc, uint8_t value) {
  if (!TinyUSBDevice.mounted()) return false;
  const uint8_t packet[4] = {0x0B, (uint8_t)(0xB0 | ((channel - 1) & 0x0F)), (uint8_t)(cc & 0x7F),
                             (uint8_t)(value & 0x7F)};
  return usbMidi.writePacket(packet);
}

static bool writePacketBlocking(const uint8_t packet[4], uint32_t deadline) {
  while (!usbMidi.writePacket(packet)) {
    if ((int32_t)(millis() - deadline) >= 0) return false;
    yield();  // let TinyUSB move data to the host
  }
  return true;
}

static void sendSysexText(const char *text) {
  if (!TinyUSBDevice.mounted()) return;
  const size_t headerLen = sizeof(SYSEX_HEADER);
  const size_t textLen = strlen(text);
  const size_t total = 1 + headerLen + textLen + 1;  // F0 .. F7
  const uint32_t deadline = millis() + SYSEX_SEND_TIMEOUT_MS;
  uint8_t packet[4];
  size_t pos = 0;
  while (pos < total) {
    uint8_t n = 0;
    uint8_t bytes[3] = {0, 0, 0};
    bool ended = false;
    while (n < 3 && pos < total) {
      uint8_t b;
      if (pos == 0) {
        b = 0xF0;
      } else if (pos <= headerLen) {
        b = SYSEX_HEADER[pos - 1];
      } else if (pos < total - 1) {
        b = (uint8_t)text[pos - 1 - headerLen] & 0x7F;
      } else {
        b = 0xF7;
        ended = true;
      }
      bytes[n++] = b;
      pos++;
    }
    // USB-MIDI code index: 0x4 = SysEx continues, 0x5/0x6/0x7 = ends with 1/2/3 bytes.
    packet[0] = ended ? (uint8_t)(0x4 + n) : 0x4;
    packet[1] = bytes[0];
    packet[2] = bytes[1];
    packet[3] = bytes[2];
    if (!writePacketBlocking(packet, deadline)) return;
  }
}

// --- MIDI input (SysEx commands) -------------------------------------------------

// Big enough for "fw data <offset> <base64 of 256 bytes>".
static char sysexBuf[400];
static size_t sysexLen = 0;
static bool inSysex = false;
static bool sysexOverflow = false;

static void handleSysex() {
  const size_t headerLen = sizeof(SYSEX_HEADER);
  if (sysexOverflow || sysexLen < headerLen) return;
  if (memcmp(sysexBuf, SYSEX_HEADER, headerLen) != 0) return;  // not for us
  static char line[sizeof(sysexBuf)];
  memcpy(line, sysexBuf + headerLen, sysexLen - headerLen);
  line[sysexLen - headerLen] = 0;
  protocolHandle(line, TRANSPORT_SYSEX);
}

static void feedSysexByte(uint8_t b) {
  if (b >= 0xF8) return;  // real-time bytes may appear anywhere
  if (b == 0xF0) {
    inSysex = true;
    sysexLen = 0;
    sysexOverflow = false;
    return;
  }
  if (!inSysex) return;
  if (b == 0xF7) {
    inSysex = false;
    handleSysex();
  } else if (b & 0x80) {
    inSysex = false;  // any other status byte aborts the message
  } else if (sysexLen < sizeof(sysexBuf)) {
    sysexBuf[sysexLen++] = (char)b;
  } else {
    sysexOverflow = true;
  }
}

static void pollMidi() {
  uint8_t packet[4];
  while (usbMidi.readPacket(packet)) {
    uint8_t n = 0;
    switch (packet[0] & 0x0F) {
      case 0x4:
      case 0x7:
        n = 3;
        break;
      case 0x6:
        n = 2;
        break;
      case 0x5:
        n = 1;
        break;
      default:
        break;  // channel messages etc. are ignored
    }
    for (uint8_t i = 0; i < n; i++) feedSysexByte(packet[1 + i]);
  }
}

// --- Serial console ------------------------------------------------------------

static char serialLine[160];
static size_t serialLen = 0;

static void sendSerialText(const char *text) {
  Serial.print(text);
  Serial.print("\r\n");
}

static void pollSerial() {
  while (Serial.available() > 0) {
    int c = Serial.read();
    if (c == '\r' || c == '\n') {
      if (serialLen > 0) {
        Serial.print("\r\n");
        serialLine[serialLen] = 0;
        serialLen = 0;
        protocolHandle(serialLine, TRANSPORT_SERIAL);
      }
    } else if (c == 0x08 || c == 0x7F) {  // backspace
      if (serialLen > 0) {
        serialLen--;
        Serial.print("\b \b");
      }
    } else if (c >= 0x20 && c < 0x7F && serialLen < sizeof(serialLine) - 1) {
      serialLine[serialLen++] = (char)c;
      Serial.write((uint8_t)c);  // echo for terminal users
    }
  }
}

// --- Status LED ------------------------------------------------------------------
// red: no plug, green: ready, brighter/whiter: pedal pressed, blue: settings changed.

static void updateLed() {
  static uint32_t last = 0;
  static uint32_t lastColor = 0xFFFFFFFF;
  uint32_t now = millis();
  if (now - last < 10) return;
  last = now;

  uint16_t r, g, b;
  if (protocolRecentlyActive()) {
    r = 0, g = 0, b = 255;
  } else if (!inputsPlugPresent()) {
    r = 120, g = 0, b = 0;
  } else {
    int16_t travel = 0;  // permille, the most-pressed enabled input
    for (uint8_t i = 0; i < NUM_INPUTS; i++) {
      if (!cfg.in[i].enabled) continue;
      InputStatus s;
      inputsStatus(i, s);
      if (s.position > travel) travel = s.position;
    }
    r = (uint16_t)(travel * 255 / 1000);
    g = 80 + (uint16_t)(travel * 175 / 1000);
    b = r;
  }
  uint16_t scale = (uint16_t)cfg.ledBrightness * 255 / 100;
  uint32_t color = ((uint32_t)(r * scale / 255) << 16) | ((uint32_t)(g * scale / 255) << 8) |
                   (uint32_t)(b * scale / 255);
  if (color != lastColor) {
    lastColor = color;
    neopixelShow(color >> 16, (color >> 8) & 0xFF, color & 0xFF);
  }
}

// --- Arduino entry points ----------------------------------------------------------

void setup() {
  configLoad();

  TinyUSBDevice.setProductDescriptor(DEVICE_NAME);
  usbMidi.setStringDescriptor(DEVICE_NAME);
  usbMidi.setCableName(1, DEVICE_NAME);
  usbMidi.begin();
  Serial.begin(115200);
  // If the host enumerated us before the MIDI interface was added, re-enumerate.
  if (TinyUSBDevice.mounted()) {
    TinyUSBDevice.detach();
    delay(10);
    TinyUSBDevice.attach();
  }

  neopixelBegin();
  inputsBegin(sendControlChange);
  protocolBegin(sendSysexText, sendSerialText);
}

void loop() {
  static uint32_t nextTick = micros();
  static bool wasMounted = false;

  uint32_t now = micros();
  if ((int32_t)(now - nextTick) >= 0) {
    nextTick += 1000;
    if ((int32_t)(now - nextTick) > 10000) nextTick = now + 1000;  // fell far behind: resync
    inputsTick();
    protocolNoteTickDuration((uint16_t)min(micros() - now, (uint32_t)65535));
  }

  bool mounted = TinyUSBDevice.mounted();
  if (mounted && !wasMounted) inputsResend();
  wasMounted = mounted;

  pollMidi();
  pollSerial();
  protocolTick();
  configTick();
  updateLed();

  if (updateApplyDue()) {
    configSaveNow();  // no-op unless a settings change is still pending
    neopixelShow(0, 0, 0);
    TinyUSBDevice.detach();  // leave the bus cleanly; the new program re-enumerates
    delay(20);
    updateApply();  // does not return
  }
}
