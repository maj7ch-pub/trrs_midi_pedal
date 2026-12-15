// SPDX-License-Identifier: MIT
//
// Electrical model: the sleeve is driven low (ground) and every other contact
// is an analog input with the SAMD21's internal pull-up (~40 kOhm) enabled.
// That reads any passive pedal on a TS/TRS plug:
//   - a switch reads ~0 when closed and ~4095 when open;
//   - a variable resistance R to ground reads 4095 * R / (R + R_pullup).
// No contact is ever driven high, so a plug shorting contacts together is safe.
//
// "Pedal present" needs both a plug in the jack (tip-switch test below) and at
// least one contact that is not open. With an adapter (TS jack -> TRRS plug),
// pulling the pedal out of the adapter leaves the plug in the Trinkey but every
// contact floating; that must read as "unplugged", not as a pressed pedal.

#include "inputs.h"

namespace {

const uint8_t CONTACT_PINS[NUM_INPUTS] = {PIN_TIP, PIN_RING1, PIN_RING2};

// All raw values are 12-bit ADC counts (0..4095); positions are Q12 (4096 = 1.0).
const int32_t FULL = 4096;
const int32_t JUMP = 256;            // larger steps bypass the smoothing filter
const int32_t MOVE_THRESHOLD = 400;  // auto polarity: travel that reveals the direction
const uint8_t DIR_CONFIRM_MS = 20;   // ...held this long, so contact scrape can't teach it
const int32_t MIN_SPAN = 400;        // auto range: never stretch less travel than this
const int32_t OPEN_LEVEL = 3900;     // a contact reading above this is open (nothing attached)
const uint8_t OPEN_DEBOUNCE_MS = 5;  // all contacts open this long = no pedal
const int32_t MIN_CAL_SPAN = 64;     // calibration: minimum usable travel
const int32_t DEAD_ZONE = 123;       // ~3 % at each end of the travel
const uint32_t SWITCH_LOCKOUT_MS = 15;     // contact-bounce suppression
const uint16_t CONTINUOUS_AFTER_MS = 60;   // auto mode: time half-way before going continuous
const uint32_t PLUG_CHECK_MS = 20;
const uint32_t PLUG_SETTLE_MS = 250;       // let the plug seat before reading the rest position
const uint8_t UNPLUG_CHECKS = 3;
const int32_t PLUG_FOLLOW_DIFF = 600;

struct State {
  int32_t filt;  // filtered reading << 4, follows switch edges at once
  int32_t slow;  // slower filter << 4 (~16 ms), for learning the range without spikes
  uint16_t rest;
  uint16_t seenMin, seenMax;
  int8_t dir;
  uint8_t dirPendingMs;
  bool continuous;
  bool swOn;
  uint16_t midMs;
  uint32_t lockUntil;
  int32_t pos;
  int16_t level;  // 0..127 before mapping to the output range
  int16_t sent;
  bool calibrating;
  uint16_t calLo, calHi;
  bool primed;
};

State st[NUM_INPUTS];
CcSender sendCc = nullptr;

bool plugPresent = false;
bool plugPending = false;
uint32_t plugPendingSince = 0;
uint8_t unplugCount = 0;
uint32_t lastPlugCheck = 0;
uint8_t allOpenMs = 0;

// --- ADC ---------------------------------------------------------------------

void adcSync() {
  while (ADC->STATUS.bit.SYNCBUSY) {
  }
}

void adcBegin() {
  // The core's init() already clocks the ADC and loads its factory calibration.
  ADC->CTRLA.bit.ENABLE = 0;
  adcSync();
  ADC->REFCTRL.reg = ADC_REFCTRL_REFSEL_INTVCC1;  // VDDANA / 2, with gain 1/2 below:
  ADC->INPUTCTRL.reg = ADC_INPUTCTRL_MUXNEG_GND | ADC_INPUTCTRL_GAIN_DIV2;  // full scale = VDDANA
  adcSync();
  ADC->CTRLB.reg = ADC_CTRLB_PRESCALER_DIV32 | ADC_CTRLB_RESSEL_16BIT;  // 1.5 MHz ADC clock
  adcSync();
  ADC->AVGCTRL.reg = ADC_AVGCTRL_SAMPLENUM_8 | ADC_AVGCTRL_ADJRES(3);  // 8x average, 12-bit result
  ADC->SAMPCTRL.reg = ADC_SAMPCTRL_SAMPLEN(6);  // ~2.3 us sampling: >10 time constants via the pull-up
  adcSync();
  ADC->CTRLA.bit.ENABLE = 1;
  adcSync();
}

// The SAMD21 disconnects a pin's pull resistor once its PMUX is switched to the
// analog function, but the ADC can still sample a pin left in GPIO mode. So
// contacts stay GPIO inputs with only the pull-up enabled (digital input
// buffer off, the "pull-up; input disabled" pin configuration).
void enablePullUpForAdc(uint8_t pin) {
  PortGroup &port = PORT->Group[g_APinDescription[pin].ulPort];
  uint32_t bit = g_APinDescription[pin].ulPin;
  port.DIRCLR.reg = 1UL << bit;
  port.OUTSET.reg = 1UL << bit;  // OUT=1 selects pull-up
  port.PINCFG[bit].reg = PORT_PINCFG_PULLEN;
}

uint16_t adcRead(uint8_t pin) {
  ADC->INPUTCTRL.bit.MUXPOS = g_APinDescription[pin].ulADCChannelNumber;
  adcSync();
  ADC->INTFLAG.reg = ADC_INTFLAG_RESRDY;
  ADC->SWTRIG.bit.START = 1;
  while (ADC->INTFLAG.bit.RESRDY == 0) {
  }
  return ADC->RESULT.reg;
}

// --- Plug detection ------------------------------------------------------------
// Without a plug, the tip contact rests on the tip-switch pin, so it follows
// that pin's pull resistor. With a plug inserted the two are separated.
// Only pull resistors are used here, so nothing is ever shorted mid-insertion.

bool detectPlug() {
  pinMode(PIN_TIP_SWITCH, INPUT_PULLDOWN);
  delayMicroseconds(40);
  int32_t pulledDown = adcRead(PIN_TIP);
  pinMode(PIN_TIP_SWITCH, INPUT_PULLUP);
  delayMicroseconds(40);
  int32_t pulledUp = adcRead(PIN_TIP);
  return pulledUp - pulledDown < PLUG_FOLLOW_DIFF;
}

// --- Per-input processing ----------------------------------------------------------

uint16_t reading(const State &s) { return (uint16_t)(s.filt >> 4); }
uint16_t steadyReading(const State &s) { return (uint16_t)(s.slow >> 4); }

void restartInput(uint8_t i) {
  State &s = st[i];
  uint16_t r = reading(s);
  s.slow = s.filt;
  s.rest = s.seenMin = s.seenMax = r;
  s.dir = 0;
  s.dirPendingMs = 0;
  s.continuous = false;
  s.swOn = false;
  s.midMs = 0;
  s.pos = 0;
  s.level = 0;
  s.sent = -1;  // send the (rest) value again so the receiver is in sync
}

// Direction of travel: configured, implied by the calibration, or learned from
// the first clear move away from the rest position (auto polarity). Learning
// needs the move to last DIR_CONFIRM_MS, so the scrape of a plug being pulled
// out cannot teach it.
void resolveDir(const InputConfig &c, State &s) {
  if (c.polarity == POL_NORMAL) {
    s.dir = -1;
  } else if (c.polarity == POL_INVERTED) {
    s.dir = 1;
  } else if (c.range == RANGE_CAL) {
    s.dir = (2 * (int32_t)s.rest >= (int32_t)c.calMin + c.calMax) ? -1 : 1;
  } else if (s.dir == 0) {
    int32_t moved = (int32_t)reading(s) - s.rest;
    int8_t candidate = moved <= -MOVE_THRESHOLD ? -1 : moved >= MOVE_THRESHOLD ? 1 : 0;
    s.dirPendingMs = candidate ? s.dirPendingMs + 1 : 0;
    if (s.dirPendingMs >= DIR_CONFIRM_MS) s.dir = candidate;
  }
}

int32_t computePosition(const InputConfig &c, const State &s) {
  if (s.dir == 0) return 0;
  int32_t restEnd, pressEnd;
  if (c.range == RANGE_CAL) {
    int32_t lo = min(c.calMin, c.calMax);
    int32_t hi = max(c.calMin, c.calMax);
    if (hi - lo < MIN_CAL_SPAN) hi = lo + MIN_CAL_SPAN;
    restEnd = s.dir < 0 ? hi : lo;
    pressEnd = s.dir < 0 ? lo : hi;
  } else if (s.dir < 0) {
    restEnd = s.seenMax;
    pressEnd = min((int32_t)s.seenMin, restEnd - MIN_SPAN);
  } else {
    restEnd = s.seenMin;
    pressEnd = max((int32_t)s.seenMax, restEnd + MIN_SPAN);
  }
  int32_t span = abs(pressEnd - restEnd) * 16;
  int32_t travel = (s.filt - restEnd * 16) * s.dir;
  int32_t pos = constrain(travel * FULL / span, 0, FULL);
  pos = (pos - DEAD_ZONE) * FULL / (FULL - 2 * DEAD_ZONE);
  return constrain(pos, 0, FULL);
}

uint8_t outputValue(const InputConfig &c, int16_t level) {
  int32_t d = ((int32_t)c.outHi - (int32_t)c.outLo) * level;
  int32_t v = c.outLo + (d >= 0 ? (d + 63) / 127 : -((-d + 63) / 127));
  return (uint8_t)constrain(v, 0, 127);
}

void processInput(uint8_t i, uint32_t now) {
  const InputConfig &c = cfg.in[i];
  State &s = st[i];
  uint16_t r = steadyReading(s);  // brief spikes must not stretch the learned range
  if (r < s.seenMin) s.seenMin = r;
  if (r > s.seenMax) s.seenMax = r;

  resolveDir(c, s);
  s.pos = computePosition(c, s);

  uint8_t mode = c.mode;
  if (mode == MODE_AUTO) {
    if (!s.continuous) {
      bool halfWay = s.pos > FULL * 15 / 100 && s.pos < FULL * 85 / 100;
      s.midMs = halfWay ? s.midMs + 1 : 0;
      if (s.midMs >= CONTINUOUS_AFTER_MS) s.continuous = true;
    }
    mode = s.continuous ? MODE_CONTINUOUS : MODE_SWITCH;
  }

  if (mode == MODE_SWITCH) {
    if ((int32_t)(now - s.lockUntil) >= 0) {
      bool on = s.swOn ? s.pos > FULL * 4 / 10 : s.pos > FULL * 6 / 10;
      if (on != s.swOn) {
        s.swOn = on;
        s.lockUntil = now + SWITCH_LOCKOUT_MS;
      }
    }
    s.level = s.swOn ? 127 : 0;
  } else {
    // Hysteresis of 3/4 step keeps the value from flickering between neighbours.
    int32_t target = s.pos * 127;
    int32_t current = (int32_t)s.level * FULL;
    if (target > current + FULL * 3 / 4 || target < current - FULL * 3 / 4) {
      s.level = (int16_t)((target + FULL / 2) / FULL);
    }
  }

  if (!c.enabled || sendCc == nullptr) return;
  uint8_t v = outputValue(c, s.level);
  if (v != s.sent && sendCc(c.channel, c.cc, v)) s.sent = v;
}

bool allContactsOpen() {
  for (uint8_t i = 0; i < NUM_INPUTS; i++) {
    if (reading(st[i]) < OPEN_LEVEL) return false;
  }
  return true;
}

void pedalGone() {
  plugPresent = false;
  plugPending = false;
  for (uint8_t i = 0; i < NUM_INPUTS; i++) inputsRelease(i);
}

void updatePlug(uint32_t now) {
  bool present = cfg.plugDetect ? detectPlug() && !allContactsOpen() : true;
  if (present) {
    unplugCount = 0;
    if (plugPresent) return;
    if (!plugPending) {
      plugPending = true;
      plugPendingSince = now;
    } else if (now - plugPendingSince >= PLUG_SETTLE_MS) {
      plugPending = false;
      plugPresent = true;
      for (uint8_t i = 0; i < NUM_INPUTS; i++) restartInput(i);
    }
  } else {
    plugPending = false;
    if (plugPresent && ++unplugCount >= UNPLUG_CHECKS) pedalGone();
  }
}

}  // namespace

void inputsBegin(CcSender sender) {
  sendCc = sender;
  pinMode(PIN_SLEEVE, OUTPUT);
  digitalWrite(PIN_SLEEVE, LOW);
  for (uint8_t i = 0; i < NUM_INPUTS; i++) {
    enablePullUpForAdc(CONTACT_PINS[i]);
    st[i] = State();
    st[i].sent = -1;
  }
  pinMode(PIN_TIP_SWITCH, INPUT_PULLUP);
  pinMode(PIN_RING1_SWITCH, INPUT_PULLUP);
  adcBegin();
  lastPlugCheck = millis();
}

void inputsTick() {
  uint32_t now = millis();
  if (now - lastPlugCheck >= PLUG_CHECK_MS) {
    lastPlugCheck = now;
    updatePlug(now);
  }
  for (uint8_t i = 0; i < NUM_INPUTS; i++) {
    State &s = st[i];
    int32_t raw16 = (int32_t)adcRead(CONTACT_PINS[i]) << 4;
    int32_t diff = raw16 - s.filt;
    if (!s.primed || abs(diff) > (JUMP << 4)) {
      s.filt = raw16;  // switch edges pass straight through
      if (!s.primed) s.slow = raw16;
      s.primed = true;
    } else {
      s.filt += diff / 8;  // ~8 ms smoothing for small changes
    }
    s.slow += (raw16 - s.slow) / 16;
    if (s.calibrating) {
      uint16_t r = steadyReading(s);
      if (r < s.calLo) s.calLo = r;
      if (r > s.calHi) s.calHi = r;
    }
  }

  // Every contact floating: the pedal was pulled out of an adapter (or the plug
  // is out). Release at once, before scraping contacts can pass for a press.
  if (cfg.plugDetect && allContactsOpen()) {
    if (allOpenMs < OPEN_DEBOUNCE_MS) allOpenMs++;
    if (plugPresent && allOpenMs >= OPEN_DEBOUNCE_MS) pedalGone();
  } else {
    allOpenMs = 0;
  }

  if (!plugPresent) return;
  for (uint8_t i = 0; i < NUM_INPUTS; i++) processInput(i, now);
}

bool inputsPlugPresent() { return plugPresent; }

void inputsStatus(uint8_t i, InputStatus &out) {
  const State &s = st[i];
  out.raw = reading(s);
  out.position = plugPresent ? (int16_t)(s.pos * 1000 / FULL) : 0;
  out.sent = s.sent;
  out.direction = s.dir;
  out.continuous = s.continuous;
  out.calibrating = s.calibrating;
  out.calLo = s.calLo;
  out.calHi = s.calHi;
}

void inputsConfigChanged(uint8_t i, bool restart) {
  if (restart && plugPresent) {
    restartInput(i);
  } else {
    st[i].sent = -1;
  }
}

void inputsRelease(uint8_t i) {
  const InputConfig &c = cfg.in[i];
  State &s = st[i];
  if (c.enabled && s.sent >= 0 && s.sent != c.outLo && sendCc && sendCc(c.channel, c.cc, c.outLo)) {
    s.sent = c.outLo;
  }
  s.level = 0;
  s.swOn = false;
  s.pos = 0;
}

void inputsResend() {
  for (uint8_t i = 0; i < NUM_INPUTS; i++) st[i].sent = -1;
}

void inputsCalibrationStart(uint8_t i) {
  State &s = st[i];
  s.calibrating = true;
  s.calLo = s.calHi = reading(s);
}

bool inputsCalibrationStop(uint8_t i) {
  State &s = st[i];
  if (!s.calibrating) return false;
  s.calibrating = false;
  if ((int32_t)s.calHi - (int32_t)s.calLo < MIN_CAL_SPAN) return false;
  cfg.in[i].calMin = s.calLo;
  cfg.in[i].calMax = s.calHi;
  cfg.in[i].range = RANGE_CAL;
  inputsConfigChanged(i, true);
  return true;
}

void inputsCalibrationCancel(uint8_t i) { st[i].calibrating = false; }
