// SPDX-License-Identifier: MIT
// Text command protocol, shared by the USB serial console and MIDI SysEx.
// See docs/protocol.md for the full description.
#pragma once

#include <Arduino.h>

enum Transport : uint8_t { TRANSPORT_SYSEX = 0, TRANSPORT_SERIAL = 1, TRANSPORT_COUNT = 2 };

typedef void (*ReplyWriter)(const char *text);

void protocolBegin(ReplyWriter sysexWriter, ReplyWriter serialWriter);
// Executes one command line and sends the reply over the same transport.
void protocolHandle(char *line, Transport transport);
// Streams monitor frames to transports that asked for them.
void protocolTick();
// Feeds the loop-timing statistic shown in monitor frames.
void protocolNoteTickDuration(uint16_t micros);
// True for a short while after a command arrived (for the status LED).
bool protocolRecentlyActive();
