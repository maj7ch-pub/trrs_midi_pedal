// SPDX-License-Identifier: MIT
// Settings page for the TRRS MIDI Pedal. Talks to the device over Web MIDI:
// commands go out as SysEx  F0 7D 'T' 'P' 01 <ASCII command> F7  and the
// device answers in the same framing with JSON. See docs/protocol.md.
'use strict';

const DEVICE_NAME = 'TRRS MIDI Pedal';
const SYSEX_HEADER = [0x7d, 0x54, 0x50, 0x01];
const KEEPALIVE_MS = 1000; // the device stops monitoring 3 s after the last "mon on"
const SILENCE_MS = 3500; // no reply for this long: the device is not answering

const INPUTS = {
  tip: { title: 'Tip', contact: 'TS/TRS tip' },
  ring1: { title: 'Ring 1', contact: 'TRS ring' },
  ring2: { title: 'Ring 2', contact: 'TRRS second ring' },
};

const CC_NAMES = {
  0: 'Bank select', 1: 'Modulation', 2: 'Breath', 4: 'Foot controller', 5: 'Portamento time',
  7: 'Volume', 8: 'Balance', 10: 'Pan', 11: 'Expression', 12: 'Effect 1', 13: 'Effect 2',
  64: 'Sustain', 65: 'Portamento', 66: 'Sostenuto', 67: 'Soft pedal', 68: 'Legato',
  69: 'Hold 2', 71: 'Resonance', 74: 'Brightness', 80: 'General purpose 5',
  81: 'General purpose 6', 82: 'General purpose 7', 83: 'General purpose 8', 91: 'Reverb',
  93: 'Chorus', 120: 'All sound off', 121: 'Reset controllers', 123: 'All notes off',
};

const $ = (sel, root = document) => root.querySelector(sel);

const ui = {
  connect: $('#connect'),
  status: $('#status'),
  portPicker: $('#port-picker'),
  ports: $('#ports'),
  connection: $('#connection'),
  pedal: $('#pedal'),
  device: $('#device'),
  led: $('#led'),
  ledValue: $('#led-value'),
  detect: $('#detect'),
  firmware: $('#firmware'),
  defaults: $('#defaults'),
  inputs: $('#inputs'),
  log: $('#log'),
  toast: $('#toast'),
  notice: $('#notice'),
  fwSummary: $('#fw-summary'),
  fwActions: $('#fw-actions'),
  fwInstall: $('#fw-install'),
  fwFactory: $('#fw-factory'),
  fwProgress: $('#fw-progress'),
  fwBar: $('#fw-bar'),
  fwStep: $('#fw-step'),
  fwHelp: $('#fw-help'),
  fwFactorySource: $('#fw-factory-source'),
  install: $('#install'),
  bootloaderStep: $('#bootloader-step'),
  bootloader: $('#bootloader'),
};

let midi = null;
let port = null; // { input, output } of the selected device
let config = null;
const cards = {}; // input id -> card elements
let keepAlive = null;
let lastHeard = 0;

// Firmware installation (see the "Firmware" section below).
const FW_CHUNK_BYTES = 256; // the device takes the image in chunks of this size
const FW_REPLY_MS = 3000;
const FW_RETURN_MS = 20000; // the board restarts within a second or two
let manifest = null; // firmware/manifest.json: the firmware this page carries
let fwBusy = false;
let fwWaiter = null; // the pending "fw" command: { resolve, reject, timer }
let restartWatch = null; // while waiting for the board to restart: { version, gone, timer }
let noticeAwaitsPedal = false; // the notice is about getting the pedal firmware back

// Starting the bootloader over USB serial (see "Installing by hand" below).
const ADAFRUIT_USB_VID = 0x239a;
const BOOTLOADER_WAIT_MS = 3000; // the board leaves USB at once when it restarts

// --- MIDI plumbing -------------------------------------------------------------

function send(command) {
  if (!port) return;
  const bytes = [0xf0, ...SYSEX_HEADER];
  for (const ch of command) bytes.push(ch.charCodeAt(0) & 0x7f);
  bytes.push(0xf7);
  try {
    port.output.send(bytes);
  } catch (err) {
    toast(`Could not send to the device: ${err.message}`);
  }
}

function devicePairs() {
  // Pair each MIDI output with the input of the same name (that is how one
  // USB-MIDI device shows up on every OS).
  const inputs = [...midi.inputs.values()].filter((p) => p.state !== 'disconnected');
  const pairs = [];
  for (const output of midi.outputs.values()) {
    if (output.state === 'disconnected') continue;
    const input = inputs.find((i) => i.name === output.name);
    if (input) pairs.push({ input, output, id: output.id, name: output.name });
  }
  return pairs;
}

function refreshPorts() {
  const pairs = devicePairs();
  const ours = pairs.filter((p) => p.name.includes(DEVICE_NAME));
  const options = ours.length ? ours : pairs;

  ui.ports.replaceChildren(
    ...options.map((p) => new Option(p.name, p.id, false, port && port.id === p.id)),
  );
  ui.portPicker.hidden = options.length === 0 || ours.length === 1;

  if (port && options.some((p) => p.id === port.id)) return; // still there
  if (ours.length) {
    selectPort(ours[0]);
  } else {
    selectPort(null);
    status(pairs.length
      ? `No “${DEVICE_NAME}” found. Plug it in, or pick a device below.`
      : `No MIDI devices found. Plug in the ${DEVICE_NAME}.`);
  }
  renderInstall();
}

function selectPort(pair) {
  if (port) port.input.onmidimessage = null;
  if (restartWatch) restartWatch.gone = true; // the board left (or came back) while restarting
  port = pair;
  config = null;
  setConnected(false);
  if (!port) return;
  status(`Talking to “${port.name}”…`);
  port.input.onmidimessage = onMidiMessage;
  send('get');
  send('mon on');
}

async function connect() {
  if (!navigator.requestMIDIAccess) {
    status('This browser has no Web MIDI. Use Chrome, Edge or Firefox.');
    return;
  }
  try {
    midi = await navigator.requestMIDIAccess({ sysex: true });
  } catch (err) {
    status(`MIDI access was not granted (${err.message}). Allow MIDI with system exclusive ` +
      'messages for this page and try again.');
    return;
  }
  ui.connect.hidden = true;
  midi.onstatechange = () => refreshPorts();
  refreshPorts();
  clearInterval(keepAlive);
  keepAlive = setInterval(tick, KEEPALIVE_MS);
}

function tick() {
  if (!port || document.hidden || fwBusy) return;
  send('mon on');
  if (config && performance.now() - lastHeard > SILENCE_MS) {
    setConnected(false);
    status(`“${port.name}” is not answering. Is the firmware installed?`);
  } else if (!config) {
    send('get');
  }
}

function onMidiMessage(event) {
  const d = event.data;
  if (d[0] === 0xf0) {
    if (d.length < 6 || !SYSEX_HEADER.every((b, i) => d[1 + i] === b)) return;
    let text = '';
    for (let i = 1 + SYSEX_HEADER.length; i < d.length - 1; i++) text += String.fromCharCode(d[i]);
    let msg;
    try {
      msg = JSON.parse(text);
    } catch {
      return; // e.g. the plain-text help reply
    }
    lastHeard = performance.now();
    handleReply(msg);
  } else if ((d[0] & 0xf0) === 0xb0 && d.length >= 3) {
    logControlChange((d[0] & 0x0f) + 1, d[1], d[2]);
  }
}

function handleReply(msg) {
  switch (msg.t) {
    case 'cfg':
      applyConfig(msg);
      break;
    case 'mon':
      applyMonitor(msg);
      break;
    case 'fw':
      if (fwWaiter) fwWaiter.resolve(msg);
      break;
    case 'err':
      if (fwWaiter) {
        fwWaiter.reject(new Error(msg.msg));
      } else {
        toast(msg.msg);
      }
      break;
    default:
      break;
  }
}

// --- Rendering -------------------------------------------------------------------

function status(text) {
  ui.status.textContent = text;
}

function toast(text) {
  ui.toast.textContent = text;
  ui.toast.hidden = false;
  clearTimeout(toast.timer);
  toast.timer = setTimeout(() => { ui.toast.hidden = true; }, 5000);
}

function setPill(el, on, text) {
  el.textContent = text;
  el.classList.toggle('on', on);
  el.classList.toggle('off', !on);
}

function setConnected(on) {
  setPill(ui.connection, on, on ? 'Connected' : 'Not connected');
  $('#browser-hint').hidden = on;
  ui.device.hidden = !config;
  ui.device.classList.toggle('stale', !on);
  ui.pedal.hidden = !on;
}

function setPedal(plug) {
  if (config && !config.detect) {
    setPill(ui.pedal, true, 'Plug detection off');
  } else {
    setPill(ui.pedal, !!plug, plug ? 'Pedal connected' : 'No pedal');
  }
}

// Sets a form control unless the user is busy with it.
function setValue(el, value) {
  if (document.activeElement === el) return;
  if (el.type === 'checkbox') {
    el.checked = !!value;
  } else {
    el.value = String(value);
  }
}

function ccLabel(cc) {
  return CC_NAMES[cc] ? `${cc} – ${CC_NAMES[cc]}` : `${cc}`;
}

function buildCard(id) {
  const node = $('#card-template').content.firstElementChild.cloneNode(true);
  const info = INPUTS[id] || { title: id, contact: '' };
  const c = {
    root: node,
    en: $('.f-en', node), ch: $('.f-ch', node), cc: $('.f-cc', node),
    mode: $('.f-mode', node), pol: $('.f-pol', node), lo: $('.f-lo', node), hi: $('.f-hi', node),
    range: $('.f-range', node), calRange: $('.cal-range', node),
    raw: $('.bar.raw', node), out: $('.bar.out', node), vRaw: $('.v-raw', node), vOut: $('.v-out', node),
    calLo: $('.mark.cal-lo', node), calHi: $('.mark.cal-hi', node),
    detected: $('.detected', node), calibrating: $('.calibrating', node), calSeen: $('.cal-seen', node),
  };
  $('.name', node).textContent = info.title;
  $('.contact', node).textContent = info.contact;
  for (let ch = 1; ch <= 16; ch++) c.ch.append(new Option(`${ch}`, ch));
  for (let cc = 0; cc < 128; cc++) c.cc.append(new Option(ccLabel(cc), cc));

  const set = (field, value) => send(`set ${id}.${field} ${value}`);
  c.en.addEventListener('change', () => set('en', c.en.checked ? 'on' : 'off'));
  for (const field of ['ch', 'cc', 'mode', 'pol', 'range']) {
    c[field].addEventListener('change', () => set(field, c[field].value));
  }
  for (const field of ['lo', 'hi']) {
    c[field].addEventListener('change', () => {
      const v = Math.max(0, Math.min(127, Math.round(Number(c[field].value) || 0)));
      c[field].value = v;
      set(field, v);
    });
  }
  $('.cal-start', node).addEventListener('click', () => {
    c.calibrating.hidden = false;
    send(`cal ${id} start`);
  });
  $('.cal-done', node).addEventListener('click', () => send(`cal ${id} stop`));
  $('.cal-cancel', node).addEventListener('click', () => send(`cal ${id} cancel`));

  ui.inputs.append(node);
  return c;
}

function applyConfig(cfg) {
  if (restartWatch) {
    // The old firmware restarts 200 ms after "verified"; anything later is the new one.
    if (!restartWatch.gone && performance.now() - restartWatch.at < 500) return;
    restartFinished(cfg);
  } else if (noticeAwaitsPedal) {
    notice(`Firmware ${cfg.fw} installed.`, 'ok'); // the pedal firmware is back
  }
  const first = !config;
  config = cfg;
  setConnected(true);
  status(`Connected to “${port.name}”. Changes are saved on the device automatically.`);
  if (first) {
    ui.inputs.replaceChildren();
    for (const key of Object.keys(cards)) delete cards[key];
  }
  setValue(ui.led, cfg.led);
  ui.ledValue.textContent = `${cfg.led} %`;
  setValue(ui.detect, cfg.detect);
  ui.firmware.textContent = `Firmware ${cfg.fw}`;
  ui.firmware.title = `Last restart: ${cfg.rst || 'unknown'}` +
    (cfg.store ? '' : ' · settings storage unavailable');
  setPedal(cfg.plug);
  renderFirmware();

  for (const input of cfg.in) {
    const c = cards[input.id] || (cards[input.id] = buildCard(input.id));
    setValue(c.en, input.en);
    for (const field of ['ch', 'cc', 'mode', 'pol', 'lo', 'hi', 'range']) setValue(c[field], input[field]);
    c.root.classList.toggle('disabled', !input.en);
    c.calRange.textContent = input.range === 'cal'
      ? `Calibrated travel: readings ${input.cmin}–${input.cmax}.`
      : 'The pedal’s travel is learned as you play; calibrate to fix it.';
  }
}

function placeMark(el, value, visible) {
  el.hidden = !visible;
  if (visible) el.style.left = `${(value / 4095) * 100}%`;
}

function applyMonitor(mon) {
  if (!config) return;
  setPedal(mon.plug);
  mon.in.forEach((m, i) => {
    const input = config.in[i];
    const c = input && cards[input.id];
    if (!c) return;
    const [raw, permille, sent, dir, continuous, calibrating, calLo, calHi] = m;
    c.raw.style.width = `${(raw / 4095) * 100}%`;
    c.vRaw.textContent = raw;
    c.out.style.width = sent < 0 ? '0' : `${(sent / 127) * 100}%`;
    c.vOut.textContent = sent < 0 ? '–' : sent;
    c.root.classList.toggle('active', input.en && permille > 0);

    if (calibrating) {
      placeMark(c.calLo, calLo, true);
      placeMark(c.calHi, calHi, true);
    } else {
      placeMark(c.calLo, input.cmin, input.range === 'cal');
      placeMark(c.calHi, input.cmax, input.range === 'cal');
    }
    c.calibrating.hidden = !calibrating;
    c.calSeen.textContent = `${calLo} – ${calHi}`;

    let text;
    if (!input.en) {
      text = 'Off: not sending.';
    } else if (!mon.plug) {
      text = 'Waiting for a pedal.';
    } else {
      const kind = input.mode === 'auto'
        ? (continuous ? 'continuous pedal' : 'switch so far (continuous once it rests half-way)')
        : input.mode === 'continuous' ? 'continuous pedal' : 'switch';
      const how = dir === 0 ? 'waiting for the first press to learn the direction'
        : dir < 0 ? 'pressing closes the contact' : 'pressing opens the contact';
      text = `${kind[0].toUpperCase()}${kind.slice(1)}; ${how}.`;
    }
    c.detected.textContent = text;
  });
}

function logControlChange(channel, cc, value) {
  const li = document.createElement('li');
  const time = new Date().toLocaleTimeString();
  li.textContent = `${time}  ch ${channel}  CC ${ccLabel(cc)}  = ${value}`;
  ui.log.prepend(li);
  while (ui.log.children.length > 40) ui.log.lastElementChild.remove();
}

// --- Firmware ----------------------------------------------------------------------
// The page carries the pedal firmware and Adafruit's factory test (assembled by
// `make site`, listed in firmware/manifest.json). It sends an image to the
// running pedal firmware in chunks over SysEx; the firmware stores it in free
// flash, checks it, copies it over itself and restarts. The bootloader and its
// USB drive are not involved. See docs/protocol.md.

const FACTORY_CONFIRM = 'Replace the pedal firmware with Adafruit’s factory test?\n\n' +
  'The board becomes a USB keyboard: with a plug in, the tip types Space and ring 1 Enter. ' +
  'A normally-closed sustain pedal holds Space down until you press it, so unplug the pedal ' +
  'first.\n\nThis page cannot reach the board afterwards. It then shows how to install the ' +
  'pedal firmware again by hand.';

const CRC_TABLE = (() => {
  const table = new Uint32Array(256);
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    table[n] = c >>> 0;
  }
  return table;
})();

function crc32Hex(bytes) {
  let c = 0xffffffff;
  for (const b of bytes) c = CRC_TABLE[(c ^ b) & 0xff] ^ (c >>> 8);
  return ((c ^ 0xffffffff) >>> 0).toString(16).padStart(8, '0');
}

// Shows a lasting message in the top panel (it stays while the board is away).
// parts: a string or an array of strings and nodes; '' hides it. kind: '', 'ok'
// or 'warn'. awaitsPedal: the message is about getting the pedal firmware back,
// and gives way to "installed" once it answers.
function notice(parts, kind = '', awaitsPedal = false) {
  const list = Array.isArray(parts) ? parts : [parts];
  noticeAwaitsPedal = !!parts && awaitsPedal;
  ui.notice.className = `notice ${kind}`;
  ui.notice.replaceChildren(...list);
  ui.notice.hidden = !parts;
}

function uf2Link() {
  if (!manifest) {
    const code = document.createElement('code');
    code.textContent = 'trrs-midi-pedal.uf2';
    return code;
  }
  const a = document.createElement('a');
  a.href = manifest.pedal.uf2;
  a.download = '';
  a.textContent = manifest.pedal.uf2.split('/').pop();
  return a;
}

async function loadManifest() {
  try {
    const response = await fetch('firmware/manifest.json', { cache: 'no-cache' });
    manifest = response.ok ? await response.json() : null;
  } catch {
    manifest = null; // e.g. the page was opened straight from web/
  }
  if (manifest) {
    for (const a of document.querySelectorAll('.uf2-link')) a.replaceWith(uf2Link());
    ui.fwFactorySource.href = manifest.factory.source;
  }
  renderFirmware();
}

function renderFirmware() {
  if (!config) return;
  const pedal = manifest && manifest.pedal;
  const canUpdate = typeof config.updmax === 'number';
  let summary;
  if (!pedal) {
    summary = [`Installed: ${config.fw}. This copy of the page carries no firmware to install ` +
      '(“make site” builds one that does).'];
  } else if (!canUpdate) {
    summary = [`Installed: ${config.fw}, which cannot install updates itself. Install ` +
      `${pedal.version} once by hand: double-tap the board’s reset button, then drag `, uf2Link(),
    ' onto the TRINKEYBOOT drive that appears.'];
  } else {
    summary = [`Installed: ${config.fw}. This page carries ${pedal.version}.`];
  }
  ui.fwSummary.replaceChildren(...summary);
  ui.fwActions.hidden = !pedal || !canUpdate;
  ui.fwHelp.hidden = !pedal || !canUpdate;
  if (pedal) {
    ui.fwInstall.textContent = `${config.fw === pedal.version ? 'Reinstall' : 'Install'} ${pedal.version}`;
  }
  ui.fwInstall.disabled = ui.fwFactory.disabled = fwBusy;
}

function showProgress(fraction, text) {
  ui.fwProgress.hidden = false;
  ui.fwBar.value = fraction;
  ui.fwStep.textContent = text;
}

// Sends one "fw ..." command and resolves with the device's "fw" reply.
function fwRequest(command) {
  return new Promise((resolve, reject) => {
    const settle = (fn) => (value) => {
      clearTimeout(timer);
      fwWaiter = null;
      fn(value);
    };
    const timer = setTimeout(settle(reject), FW_REPLY_MS, new Error('the board stopped answering'));
    fwWaiter = { resolve: settle(resolve), reject: settle(reject) };
    send(command);
  });
}

async function fetchImage(image) {
  let response = null;
  try {
    response = await fetch(image.bin, { cache: 'no-cache' });
  } catch {
    // reported below
  }
  if (!response || !response.ok) throw new Error(`could not download ${image.bin}`);
  const data = new Uint8Array(await response.arrayBuffer());
  if (data.length !== image.size || crc32Hex(data) !== image.crc32) {
    throw new Error(`the downloaded ${image.bin} is damaged or out of date; reload the page`);
  }
  return data;
}

async function installFirmware(key) {
  const image = manifest && manifest[key];
  if (!image || fwBusy || !port || !config) return;
  const before = config.fw;
  fwBusy = true;
  ui.device.inert = true;
  renderFirmware();
  notice('');
  showProgress(0, `Downloading ${image.name} ${image.version}…`);
  try {
    const data = await fetchImage(image);
    if (data.length > config.updmax) {
      throw new Error(`it is larger than the ${config.updmax} bytes the board can take`);
    }
    send('mon off');
    await fwRequest(`fw begin ${data.length} ${image.crc32}`);
    for (let offset = 0; offset < data.length; offset += FW_CHUNK_BYTES) {
      const chunk = data.subarray(offset, offset + FW_CHUNK_BYTES);
      const reply = await fwRequest(`fw data ${offset} ${btoa(String.fromCharCode(...chunk))}`);
      if (reply.next !== offset + chunk.length) throw new Error('the board lost track of the transfer');
      const percent = Math.round((100 * reply.next) / data.length);
      showProgress(reply.next / data.length, `Sending ${image.name} ${image.version}: ${percent} %`);
    }
    showProgress(1, 'Checking…');
    const reply = await fwRequest('fw finish');
    if (reply.state !== 'verified') throw new Error('the board did not accept the image');
    awaitRestart(key, image);
  } catch (err) {
    send('fw abort');
    send('mon on');
    notice(`Firmware not installed: ${err.message}. The board still runs firmware ${before}.`, 'warn');
  } finally {
    fwBusy = false;
    ui.device.inert = false;
    ui.fwProgress.hidden = true;
    renderFirmware();
  }
}

// The board installs the verified image and restarts a moment after "verified".
function awaitRestart(key, image) {
  config = null;
  setConnected(false);
  if (key === 'factory') {
    status('');
    notice('Factory firmware installed. The board restarts as a USB keyboard: with a plug in, ' +
      'the tip types Space and ring 1 Enter. This page cannot reach it any more. To get the ' +
      'pedal firmware back, follow the steps below.', '', true);
    return;
  }
  status('Waiting for the board to restart…');
  notice(`Installing firmware ${image.version}; the board restarts…`);
  const timer = setTimeout(() => {
    restartWatch = null;
    notice([`The board has not come back after installing firmware ${image.version}. Unplug it ` +
      'and plug it back in. If a TRINKEYBOOT drive appears instead, drag ', uf2Link(),
    ' onto it.'], 'warn', true);
    renderInstall();
  }, FW_RETURN_MS);
  restartWatch = { version: image.version, at: performance.now(), gone: false, timer };
}

function restartFinished(cfg) {
  clearTimeout(restartWatch.timer);
  const { version } = restartWatch;
  restartWatch = null;
  if (cfg.fw === version) {
    notice(`Firmware ${version} installed.`, 'ok');
  } else {
    notice(`The board restarted, but it runs firmware ${cfg.fw} instead of ${version}.`, 'warn');
  }
}

// --- Installing by hand ------------------------------------------------------------
// A board running other firmware (a new one runs Adafruit's factory test) has no
// MIDI, so the page cannot update it. The steps in #install get the pedal
// firmware on it through the UF2 bootloader: start the bootloader, then drag the
// .uf2 file onto the TRINKEYBOOT drive.

function renderInstall() {
  // Shown while MIDI works but no pedal answers, except during the moment a
  // board restarts into firmware this page has just sent it.
  const ours = midi ? devicePairs().filter((p) => p.name.includes(DEVICE_NAME)) : [];
  ui.install.hidden = !midi || ours.length > 0 || !!restartWatch;
}

// Arduino-style firmware, ours and Adafruit's factory test alike, restarts into
// the bootloader when its USB serial port is set to 1200 baud and then dropped
// (DTR off). That spares the double-tap; it needs Web Serial.
async function startBootloader() {
  let serialPort;
  try {
    serialPort = await navigator.serial.requestPort({ filters: [{ usbVendorId: ADAFRUIT_USB_VID }] });
  } catch {
    return; // the list was closed without picking a device
  }
  ui.bootloader.disabled = true;
  try {
    const left = new Promise((resolve) => {
      serialPort.addEventListener('disconnect', () => resolve(true), { once: true });
      setTimeout(resolve, BOOTLOADER_WAIT_MS, false);
    });
    await serialPort.open({ baudRate: 1200 });
    try {
      await serialPort.setSignals({ dataTerminalReady: true });
      await serialPort.setSignals({ dataTerminalReady: false }); // the board restarts here
    } catch {
      // the board may already be gone
    } finally {
      await serialPort.close().catch(() => {});
    }
    if (await left) {
      notice(['The Trinkey is starting its bootloader. When the TRINKEYBOOT drive appears, drag ',
        uf2Link(), ' onto it.'], '', true);
    } else {
      notice('The Trinkey did not restart. Double-tap its reset button instead. If a TRINKEYBOOT ' +
        'drive is already there, the board is in its bootloader: drag the file onto that drive.',
      'warn', true);
    }
  } catch (err) {
    notice(`Could not open the Trinkey’s serial port (${err.message}). Close any other program ` +
      'that uses it, or double-tap the reset button instead.', 'warn', true);
  } finally {
    ui.bootloader.disabled = false;
  }
}

// --- Global controls ------------------------------------------------------------

ui.connect.addEventListener('click', connect);
ui.ports.addEventListener('change', () => {
  const pair = devicePairs().find((p) => p.id === ui.ports.value);
  if (pair) selectPort(pair);
});
ui.led.addEventListener('input', () => { ui.ledValue.textContent = `${ui.led.value} %`; });
ui.led.addEventListener('change', () => send(`set led ${ui.led.value}`));
ui.detect.addEventListener('change', () => send(`set detect ${ui.detect.checked ? 'on' : 'off'}`));
ui.defaults.addEventListener('click', () => {
  if (confirm('Reset every setting on the device to the factory defaults?')) send('defaults');
});
ui.fwInstall.addEventListener('click', () => installFirmware('pedal'));
ui.fwFactory.addEventListener('click', () => {
  if (confirm(FACTORY_CONFIRM)) installFirmware('factory');
});
ui.bootloaderStep.hidden = !('serial' in navigator);
ui.bootloader.addEventListener('click', startBootloader);
document.addEventListener('visibilitychange', () => {
  if (!document.hidden && port && !fwBusy) send('mon on');
});
loadManifest();

// Reconnect without a click when the browser already allows MIDI for this page.
(async () => {
  if (!navigator.requestMIDIAccess) {
    status('This browser has no Web MIDI. Use Chrome, Edge or Firefox.');
    ui.connect.disabled = true;
    return;
  }
  try {
    const perm = await navigator.permissions.query({ name: 'midi', sysex: true });
    if (perm.state === 'granted') connect();
  } catch {
    // Permission query not supported for MIDI (e.g. Firefox): wait for the button.
  }
})();
