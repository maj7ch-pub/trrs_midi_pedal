// SPDX-License-Identifier: MIT
#include "protocol.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "config.h"
#include "inputs.h"
#include "update.h"

namespace {

const uint32_t MONITOR_PERIOD_MS = 50;
const uint32_t SYSEX_MONITOR_LEASE_MS = 3000;  // the web page renews it every second
const uint32_t ACTIVITY_MS = 120;

const char *const MODE_NAMES[] = {"auto", "continuous", "switch"};
const char *const POL_NAMES[] = {"auto", "normal", "inverted"};
const char *const RANGE_NAMES[] = {"auto", "cal"};

ReplyWriter writers[TRANSPORT_COUNT];
bool monitorOn[TRANSPORT_COUNT];
uint32_t sysexMonitorUntil = 0;
uint32_t lastMonitor = 0;
uint16_t tickMaxUs = 0;
uint32_t lastCommandAt = 0;
bool anyCommand = false;

char out[1024];
size_t outLen = 0;

void clearOut() {
  outLen = 0;
  out[0] = 0;
}

void append(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void append(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(out + outLen, sizeof(out) - outLen, fmt, ap);
  va_end(ap);
  if (n > 0) outLen = min(outLen + (size_t)n, sizeof(out) - 1);
}

void send(Transport t) {
  if (writers[t]) writers[t](out);
}

void replyError(Transport t, const char *msg) {
  clearOut();
  append("{\"t\":\"err\",\"msg\":\"%s\"}", msg);
  send(t);
}

void replyOk(Transport t) {
  clearOut();
  append("{\"t\":\"ok\"}");
  send(t);
}

// Why the chip last reset (kept by the hardware until the next reset).
const char *resetCause() {
  uint8_t r = PM->RCAUSE.reg;
  if (r & PM_RCAUSE_SYST) return "software";  // firmware update or bootloader request
  if (r & PM_RCAUSE_WDT) return "watchdog";
  if (r & PM_RCAUSE_EXT) return "button";
  if (r & (PM_RCAUSE_BOD33 | PM_RCAUSE_BOD12)) return "brownout";
  if (r & PM_RCAUSE_POR) return "power";
  return "unknown";
}

void buildConfig() {
  clearOut();
  append("{\"t\":\"cfg\",\"fw\":\"%s\",\"rst\":\"%s\",\"updmax\":%lu,\"led\":%u,\"detect\":%u,\"store\":%u,"
         "\"plug\":%u,\"in\":[",
         FW_VERSION, resetCause(), (unsigned long)updateCapacity(), (unsigned)cfg.ledBrightness,
         (unsigned)cfg.plugDetect, (unsigned)configStorageAvailable(), (unsigned)inputsPlugPresent());
  for (uint8_t i = 0; i < NUM_INPUTS; i++) {
    const InputConfig &c = cfg.in[i];
    append("%s{\"id\":\"%s\",\"en\":%u,\"ch\":%u,\"cc\":%u,\"mode\":\"%s\",\"pol\":\"%s\","
           "\"range\":\"%s\",\"lo\":%u,\"hi\":%u,\"cmin\":%u,\"cmax\":%u}",
           i ? "," : "", INPUT_NAMES[i], (unsigned)c.enabled, (unsigned)c.channel, (unsigned)c.cc,
           MODE_NAMES[c.mode], POL_NAMES[c.polarity], RANGE_NAMES[c.range], (unsigned)c.outLo,
           (unsigned)c.outHi, (unsigned)c.calMin, (unsigned)c.calMax);
  }
  append("]}");
}

// Monitor frame: per input [raw, position permille, last sent value,
// direction, continuous, calibrating, calibration low, calibration high].
void buildMonitor() {
  clearOut();
  append("{\"t\":\"mon\",\"plug\":%u,\"us\":%u,\"up\":%lu,\"in\":[", (unsigned)inputsPlugPresent(),
         (unsigned)tickMaxUs, (unsigned long)(millis() / 1000));
  for (uint8_t i = 0; i < NUM_INPUTS; i++) {
    InputStatus s;
    inputsStatus(i, s);
    append("%s[%u,%d,%d,%d,%u,%u,%u,%u]", i ? "," : "", (unsigned)s.raw, (int)s.position,
           (int)s.sent, (int)s.direction, (unsigned)s.continuous, (unsigned)s.calibrating,
           (unsigned)s.calLo, (unsigned)s.calHi);
  }
  append("]}");
}

int findInput(const char *name) {
  for (uint8_t i = 0; i < NUM_INPUTS; i++) {
    if (strcasecmp(name, INPUT_NAMES[i]) == 0) return i;
  }
  return -1;
}

bool parseInt(const char *s, long lo, long hi, long &v) {
  char *end;
  v = strtol(s, &end, 10);
  return *s != 0 && *end == 0 && v >= lo && v <= hi;
}

bool parseBool(const char *s, long &v) {
  if (!strcasecmp(s, "1") || !strcasecmp(s, "on") || !strcasecmp(s, "true")) {
    v = 1;
    return true;
  }
  if (!strcasecmp(s, "0") || !strcasecmp(s, "off") || !strcasecmp(s, "false")) {
    v = 0;
    return true;
  }
  return false;
}

bool parseName(const char *s, const char *const *names, uint8_t count, long &v) {
  for (uint8_t i = 0; i < count; i++) {
    if (!strcasecmp(s, names[i])) {
      v = i;
      return true;
    }
  }
  return false;
}

void cmdSet(char *key, char *value, Transport t) {
  if (!key || !value) return replyError(t, "usage: set <key> <value>");
  long v;
  if (!strcasecmp(key, "led")) {
    if (!parseInt(value, 0, 100, v)) return replyError(t, "led must be 0..100");
    cfg.ledBrightness = (uint8_t)v;
  } else if (!strcasecmp(key, "detect")) {
    if (!parseBool(value, v)) return replyError(t, "detect must be on or off");
    cfg.plugDetect = (uint8_t)v;
  } else {
    char *dot = strchr(key, '.');
    if (!dot) return replyError(t, "unknown setting");
    *dot = 0;
    int i = findInput(key);
    if (i < 0) return replyError(t, "unknown input (tip, ring1, ring2)");
    const char *field = dot + 1;
    InputConfig next = cfg.in[i];
    bool restart = false;
    if (!strcasecmp(field, "en")) {
      if (!parseBool(value, v)) return replyError(t, "en must be on or off");
      next.enabled = (uint8_t)v;
    } else if (!strcasecmp(field, "ch")) {
      if (!parseInt(value, 1, 16, v)) return replyError(t, "ch must be 1..16");
      next.channel = (uint8_t)v;
    } else if (!strcasecmp(field, "cc")) {
      if (!parseInt(value, 0, 127, v)) return replyError(t, "cc must be 0..127");
      next.cc = (uint8_t)v;
    } else if (!strcasecmp(field, "mode")) {
      if (!parseName(value, MODE_NAMES, 3, v)) return replyError(t, "mode must be auto, continuous or switch");
      next.mode = (uint8_t)v;
      restart = true;
    } else if (!strcasecmp(field, "pol")) {
      if (!parseName(value, POL_NAMES, 3, v)) return replyError(t, "pol must be auto, normal or inverted");
      next.polarity = (uint8_t)v;
      restart = true;
    } else if (!strcasecmp(field, "range")) {
      if (!parseName(value, RANGE_NAMES, 2, v)) return replyError(t, "range must be auto or cal");
      next.range = (uint8_t)v;
      restart = true;
    } else if (!strcasecmp(field, "lo")) {
      if (!parseInt(value, 0, 127, v)) return replyError(t, "lo must be 0..127");
      next.outLo = (uint8_t)v;
    } else if (!strcasecmp(field, "hi")) {
      if (!parseInt(value, 0, 127, v)) return replyError(t, "hi must be 0..127");
      next.outHi = (uint8_t)v;
    } else if (!strcasecmp(field, "cmin")) {
      if (!parseInt(value, 0, 4095, v)) return replyError(t, "cmin must be 0..4095");
      next.calMin = (uint16_t)v;
      restart = true;
    } else if (!strcasecmp(field, "cmax")) {
      if (!parseInt(value, 0, 4095, v)) return replyError(t, "cmax must be 0..4095");
      next.calMax = (uint16_t)v;
      restart = true;
    } else {
      return replyError(t, "unknown field (en, ch, cc, mode, pol, range, lo, hi, cmin, cmax)");
    }
    const InputConfig &cur = cfg.in[i];
    if (next.enabled != cur.enabled || next.channel != cur.channel || next.cc != cur.cc ||
        next.outLo != cur.outLo) {
      inputsRelease(i);  // don't leave a value (e.g. sustain on) hanging on the old routing
    }
    cfg.in[i] = next;
    inputsConfigChanged(i, restart);
  }
  configMarkDirty();
  buildConfig();
  send(t);
}

void cmdCal(char *name, char *action, Transport t) {
  if (!name || !action) return replyError(t, "usage: cal <input> start|stop|cancel");
  int i = findInput(name);
  if (i < 0) return replyError(t, "unknown input (tip, ring1, ring2)");
  if (!strcasecmp(action, "start")) {
    inputsCalibrationStart(i);
  } else if (!strcasecmp(action, "stop")) {
    if (!inputsCalibrationStop(i)) {
      return replyError(t, "calibration failed: the pedal hardly moved");
    }
    configMarkDirty();
  } else if (!strcasecmp(action, "cancel")) {
    inputsCalibrationCancel(i);
  } else {
    return replyError(t, "usage: cal <input> start|stop|cancel");
  }
  buildConfig();
  send(t);
}

void cmdMonitor(char *arg, Transport t) {
  long v;
  if (!arg || !parseBool(arg, v)) return replyError(t, "usage: mon on|off");
  monitorOn[t] = v != 0;
  if (t == TRANSPORT_SYSEX) sysexMonitorUntil = millis() + SYSEX_MONITOR_LEASE_MS;
  if (monitorOn[t]) {
    buildMonitor();
    send(t);
  } else {
    replyOk(t);
  }
}

void replyUpdate(Transport t) {
  clearOut();
  append("{\"t\":\"fw\",\"state\":\"%s\",\"size\":%lu,\"next\":%lu,\"max\":%lu}", updateStateName(),
         (unsigned long)updateSize(), (unsigned long)updateNext(), (unsigned long)updateCapacity());
  send(t);
}

// fw                        status
// fw begin <size> <crc32>   start receiving an image (crc32 in hex)
// fw data <offset> <base64> one chunk of UPDATE_CHUNK_BYTES (the last may be shorter)
// fw finish                 verify, then install and restart
// fw abort                  forget the image
void cmdFirmware(char *action, char *a, char *b, Transport t) {
  const char *err = nullptr;
  if (!action) {
    // status only
  } else if (!strcasecmp(action, "begin")) {
    long size;
    char *end = nullptr;
    unsigned long crc = b ? strtoul(b, &end, 16) : 0;
    if (!a || !b || !parseInt(a, 1, 0x40000, size) || !*b || *end) {
      return replyError(t, "usage: fw begin <size> <crc32 hex>");
    }
    err = updateBegin((uint32_t)size, (uint32_t)crc);
  } else if (!strcasecmp(action, "data")) {
    long offset;
    if (!a || !b || !parseInt(a, 0, 0x40000, offset)) return replyError(t, "usage: fw data <offset> <base64>");
    err = updateData((uint32_t)offset, b);
  } else if (!strcasecmp(action, "finish")) {
    err = updateFinish();
  } else if (!strcasecmp(action, "abort")) {
    updateAbort();
  } else {
    return replyError(t, "usage: fw [begin|data|finish|abort]");
  }
  if (err) return replyError(t, err);
  replyUpdate(t);
}

void cmdHelp(Transport t) {
  clearOut();
  append(
      "commands:\r\n"
      "  get                      show settings (JSON)\r\n"
      "  set <input>.<field> <v>  input: tip ring1 ring2\r\n"
      "      fields: en on|off, ch 1-16, cc 0-127, mode auto|continuous|switch,\r\n"
      "              pol auto|normal|inverted, range auto|cal, lo 0-127, hi 0-127,\r\n"
      "              cmin 0-4095, cmax 0-4095\r\n"
      "  set led 0-100            status LED brightness\r\n"
      "  set detect on|off        only send while a plug is detected\r\n"
      "  cal <input> start|stop|cancel   learn the pedal's travel\r\n"
      "  mon on|off               stream live readings\r\n"
      "  resend                   send every input's current value again\r\n"
      "  save                     write settings to flash now (also automatic)\r\n"
      "  defaults                 restore factory settings\r\n"
      "  fw                       firmware update status (the web page sends updates)");
  send(t);
}

char *nextToken(char *&p) {
  while (*p == ' ' || *p == '\t') p++;
  if (!*p) return nullptr;
  char *start = p;
  while (*p && *p != ' ' && *p != '\t') p++;
  if (*p) *p++ = 0;
  return start;
}

}  // namespace

void protocolBegin(ReplyWriter sysexWriter, ReplyWriter serialWriter) {
  writers[TRANSPORT_SYSEX] = sysexWriter;
  writers[TRANSPORT_SERIAL] = serialWriter;
}

void protocolHandle(char *line, Transport t) {
  char *p = line;
  char *cmd = nextToken(p);
  if (!cmd) return;
  if (strcasecmp(cmd, "mon") != 0) {  // monitor keep-alives don't flash the LED
    lastCommandAt = millis();
    anyCommand = true;
  }
  char *a = nextToken(p);
  char *b = nextToken(p);
  char *c = nextToken(p);
  if (!strcasecmp(cmd, "get")) {
    buildConfig();
    send(t);
  } else if (!strcasecmp(cmd, "set")) {
    cmdSet(a, b, t);
  } else if (!strcasecmp(cmd, "cal")) {
    cmdCal(a, b, t);
  } else if (!strcasecmp(cmd, "mon")) {
    cmdMonitor(a, t);
  } else if (!strcasecmp(cmd, "resend")) {
    inputsResend();
    replyOk(t);
  } else if (!strcasecmp(cmd, "save")) {
    if (configSaveNow()) {
      replyOk(t);
    } else {
      replyError(t, "settings could not be stored");
    }
  } else if (!strcasecmp(cmd, "defaults")) {
    for (uint8_t i = 0; i < NUM_INPUTS; i++) inputsRelease(i);
    configDefaults(cfg);
    for (uint8_t i = 0; i < NUM_INPUTS; i++) inputsConfigChanged(i, true);
    configMarkDirty();
    buildConfig();
    send(t);
  } else if (!strcasecmp(cmd, "fw")) {
    cmdFirmware(a, b, c, t);
  } else if (!strcasecmp(cmd, "help") || !strcmp(cmd, "?")) {
    cmdHelp(t);
  } else {
    replyError(t, "unknown command (try help)");
  }
}

void protocolTick() {
  uint32_t now = millis();
  if (monitorOn[TRANSPORT_SYSEX] && (int32_t)(now - sysexMonitorUntil) >= 0) {
    monitorOn[TRANSPORT_SYSEX] = false;
  }
  if (!monitorOn[TRANSPORT_SYSEX] && !monitorOn[TRANSPORT_SERIAL]) return;
  if (now - lastMonitor < MONITOR_PERIOD_MS) return;
  lastMonitor = now;
  buildMonitor();
  tickMaxUs = 0;
  for (uint8_t t = 0; t < TRANSPORT_COUNT; t++) {
    if (monitorOn[t]) send((Transport)t);
  }
}

void protocolNoteTickDuration(uint16_t us) {
  if (us > tickMaxUs) tickMaxUs = us;
}

bool protocolRecentlyActive() { return anyCommand && millis() - lastCommandAt < ACTIVITY_MS; }
