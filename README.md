# TRRS MIDI Pedal

Firmware that turns an [Adafruit TRRS Trinkey](https://www.adafruit.com/product/5954)
into a USB-MIDI interface for sustain and expression pedals. Plug a pedal into
the Trinkey and the Trinkey into a computer, and the pedal shows up as a MIDI
device called **TRRS MIDI Pedal** that sends Control Change messages. You change
its settings from a web page in the browser; they are stored on the device.

- Each of the jack's three signal contacts (tip, ring 1, ring 2) is an input
  with its own MIDI channel, controller number and output range.
- Works with on/off (switch) pedals and with continuous (half-damper or
  expression) pedals. It works out the type and the polarity by itself, or
  you can set them.
- Class-compliant USB-MIDI: no driver needed on macOS, Windows, Linux, iOS or
  Android.
- Settings page: one static HTML file using Web MIDI, with live meters,
  calibration and a log of the MIDI it sends. Nothing to install.
- The same page installs firmware updates over MIDI in a few seconds, and can
  put Adafruit's factory firmware back. No boot drive involved.
- The status LED shows whether a pedal is detected and how far it is pressed.
- MIT licensed.

## What you need

- An Adafruit TRRS Trinkey.
- A pedal. Most keyboard pedals have a 6.35 mm (¼″) plug, so you also need an
  adapter from a 6.35 mm jack to a 3.5 mm plug. A TRS (stereo) adapter works
  for every pedal type; see [Connecting a pedal](#connecting-a-pedal).
- A browser with Web MIDI for the settings page: Chrome, Edge or another
  Chromium browser. Firefox should also work but has not been tried yet.
  Safari has no Web MIDI.

## Quick start

1. **Install the firmware.**
   1. Download [`trrs-midi-pedal.uf2`](https://maj7.ch/trrs-midi-pedal/settings/firmware/trrs-midi-pedal.uf2)
      from maj7.ch, or build it yourself (see
      [Building from source](#building-from-source)).
   2. Plug in the Trinkey and press its reset button twice, quickly. A drive
      called `TRINKEYBOOT` appears.
   3. Copy the `.uf2` file onto that drive. The Trinkey restarts as
      "TRRS MIDI Pedal" on its own.

   macOS may then warn that the disk was not ejected properly. The warning is
   harmless: the board restarts the moment the copy is complete. You only do
   this once: later versions install from the settings page (see
   [Updating the firmware](#updating-the-firmware)).

   The settings page shows these steps too, with the file, whenever it finds
   no pedal. In browsers with Web Serial (Chrome, Edge) it also has a
   **Start the bootloader…** button that does the double-tap for you (see
   [Restoring the factory firmware](#restoring-the-factory-firmware)).
2. **Plug in the pedal.** The LED turns green; it is red while no pedal is
   detected.
3. **Play.** Out of the box, the tip and ring 1 both send CC 64 (sustain) on
   channel 1, so a standard sustain pedal works through either kind of adapter.
   Polarity is learned from your first press.
4. **Change settings** (optional). Open the
   [settings page](https://maj7.ch/trrs-midi-pedal/settings/), click
   **Connect**, and allow MIDI access with system exclusive messages when the
   browser asks. From a checkout, `make serve` serves the same page locally
   (`http://localhost:8000/settings/`).

## Updating the firmware

The settings page carries the firmware it was published with. Its
**Firmware** panel shows the version on the board and the version on the page.
**Install** (or **Reinstall**) sends the page's version to the board over MIDI:

1. The page sends the image to the running firmware in 256-byte pieces. The
   firmware stores them in the free part of its flash, above itself, and checks
   each write.
2. Once everything has arrived, the firmware checks the image's CRC-32 and that
   it is a program for this board.
3. It then copies the image over itself from a routine in RAM, and restarts
   into the new version.

The whole update takes about two seconds. Your settings are kept, and the
bootloader is not used, so no `TRINKEYBOOT` drive appears.

- **Interrupted transfer.** If the transfer stops (tab closed, cable pulled,
  bad image), nothing changes: the board keeps running its current firmware.
- **Power lost while copying.** If the board loses power during the second in
  which the new firmware is copied into place, the firmware is incomplete. The
  board then starts in its bootloader by itself: drag `trrs-midi-pedal.uf2`
  (linked on the [settings page](https://maj7.ch/trrs-midi-pedal/settings/)
  and in the [Quick start](#quick-start)) onto the `TRINKEYBOOT` drive.
- **Version 0.1.0 cannot update itself.** Install a newer version once by hand,
  as in the [Quick start](#quick-start).

## Restoring the factory firmware

**Restore factory firmware…** on the same panel installs Adafruit's
factory-test sketch for the TRRS Trinkey, most likely what the board came
with. It is built from Adafruit's MIT-licensed source, kept in
[factory/](factory/README.md).

With that firmware the board is a USB keyboard:

- With a plug in, the tip types **Space** and ring 1 types **Enter** while
  they touch the sleeve.
- A normally-closed sustain pedal touches the sleeve at rest, so it holds
  Space down until you press it. Unplug the pedal before restoring.
- The factory firmware has no MIDI, so the settings page cannot reach the
  board any more.

To get the pedal firmware back, open the settings page. When it finds no
pedal, it shows how to install the pedal firmware by hand:

1. Start the bootloader. Either double-tap the reset button, or click
   **Start the bootloader…** and pick the Trinkey from the list the browser
   shows.
   - The button opens the board's USB serial port at 1200 baud and closes it
     again. Firmware built with Arduino, the factory test included, restarts
     into its bootloader when that happens.
   - The button needs Web Serial. In a browser without it, the page shows only
     the double-tap.
2. Drag `trrs-midi-pedal.uf2` (linked on the page) onto the `TRINKEYBOOT`
   drive. macOS may warn that the disk was not ejected properly; the warning
   is harmless.

The page connects to the board as soon as it is back. From a checkout,
`make upload` does both steps without the macOS warning.

Settings you made earlier are still stored on the board and come back with
the pedal firmware.

## Connecting a pedal

The firmware drives the sleeve to ground. Every other contact is an input with
a pull-up. It reads about 0 when connected to the sleeve and about 4095 when
open, and a variable resistance to the sleeve reads in between. No contact is
ever driven high, so plugging and unplugging cannot short anything.

| Pedal and adapter | What the Trinkey sees | Settings |
|---|---|---|
| TS (mono) sustain pedal through a TS or TRS adapter | Switch on the tip; ring 2 is grounded by the plug's sleeve | Defaults work |
| Adapter that routes the pedal to the ring | Switch on ring 1 | Defaults work |
| TRS continuous/half-damper sustain pedal | Variable resistance on the tip (some models use the ring) | Defaults should work, but this is untested: auto mode turns continuous once you hold the pedal half-way |
| TRS expression pedal (wiper on the tip) | Variable reading on the tip; the ring sits at a fixed level | Set the tip's controller to 11 (Expression) and its mode to Continuous, and turn ring 1 off |
| Dual footswitch on one TRS plug | Switch on the tip and one on ring 1 | Give ring 1 its own controller (e.g. 67, soft pedal) |

Because the tip and ring 1 both send CC 64 by default, a pedal that drives
both contacts at once needs one of them changed or turned off.

### Plug detection

The jack has a switch contact that tells whether a plug is inserted. A pedal
counts as present when a plug is in the jack and at least one contact is not
open.

- When the plug comes out, every input sends its released value at once, so
  sustain cannot get stuck on.
- When a plug goes in, the firmware waits 250 ms for it to seat. It then
  takes the current position as "released", so pressing the pedal while
  plugging in teaches the wrong polarity.

Turn plug detection off (settings page, or `set detect off`) for a pedal whose
contacts are all open at rest, for example a normally-open switch with an
adapter that leaves both rings unconnected. Otherwise the firmware cannot tell
that pedal from an empty adapter.

## Status LED

| Colour | Meaning |
|---|---|
| Red | No pedal detected |
| Green | Pedal connected, not pressed |
| Green → white | Pedal pressed; the whiter, the further |
| Blue flash | A setting was changed or a command was received |

The brightness can be set on the settings page (default 30 %).

## How the readings become MIDI

- **Polarity.** Normal: pressing closes the contact (a normally-open
  pedal). Inverted: pressing opens it (normally-closed). Auto: the
  position at plug-in counts as released, and the first clear movement of at
  least 10 % of the range, held for 20 ms, sets the direction. That is what
  most keyboards do at power-up.
- **Mode.**
  - Switch sends only the released and pressed values. It turns on above
    60 % of the travel and off below 40 %, and ignores contact bounce for 15 ms.
  - Continuous sends 0–127 in proportion to the travel, with about 3 % dead
    zone at each end and a little hysteresis so values don't flicker.
  - Auto starts as a switch and becomes continuous once the pedal rests
    between 15 % and 85 % for 60 ms.
- **Travel.** "Learned" stretches the range to the extremes seen since
  plug-in. "Calibrated" uses fixed end points: press **Calibrate…**, move
  the pedal through its whole travel, press **Done**.
- **Output range.** The released and pressed values (default 0 and 127)
  can be anything from 0 to 127. Set released above pressed to invert the output.

The firmware samples every contact once per millisecond, averaging 8 ADC
readings. A switch edge goes out at once; small changes are smoothed over
about 8 ms.

## Known limitations

- **Pulling a normally-closed pedal out of its adapter looks like a press.**
  With the adapter still in the Trinkey, the tip is left open, and that is
  exactly what pressing a normally-closed pedal does. If ring 2 is grounded
  by the adapter (as with a TRS adapter), the firmware cannot tell the two
  apart, and sustain stays on until you plug the pedal back in. Unplug at the
  Trinkey instead: that is detected and releases everything.
- **Loose or worn adapters.** An intermittent contact reads as quick presses.
  If the LED flickers between green and white while you wiggle the plug,
  replace the adapter, or turn off the input that the pedal does not use.
- **macOS queues MIDI while no app listens.** The device then holds on to the
  last few dozen messages, and an app that opens the port gets them in one
  burst. The last of them is the current state.
- **Settings page browser support.** Web MIDI needs Chrome, Edge or another
  Chromium browser (desktop or Android), or Firefox, which asks you to install
  a small "site permission add-on" first. Safari and every browser on iOS
  lack Web MIDI. Changing settings from the serial console works everywhere.

## Serial console

The Trinkey also appears as a serial port, with the same commands the settings
page uses. Open it with `make monitor`, or any terminal at 115200 baud, and
type `help`:

```
get                       show settings (JSON)
set tip.cc 11             tip sends CC 11 (expression)
set ring1.en off          stop sending for ring 1
set tip.mode continuous   always continuous
set tip.pol inverted      normally-closed pedal
cal tip start / cal tip stop
mon on / mon off          stream live readings
defaults                  factory settings
```

Don't open the port at 1200 baud: on this board, closing it at 1200 baud
restarts it into the bootloader. The full protocol is described in
[docs/protocol.md](docs/protocol.md).

## Building from source

Needs `make`, `curl`, Python 3 and a Unix shell (macOS or Linux). The toolchain
(arduino-cli 1.6.0 and the Adafruit SAMD core 1.7.17) is downloaded into the
project folder, and so is the website's one Python package (markdown-it-py
4.3.0, in a virtual environment); nothing is installed system-wide.

```sh
make setup    # once: download arduino-cli, the board support package and markdown-it-py
make build    # compile; writes build/trrs_midi_pedal.ino.bin and build/trrs-midi-pedal.uf2
make upload   # flash a connected Trinkey (PORT=/dev/... to pick one)
make factory  # compile Adafruit's factory-test sketch into build/factory
make site     # the website, with both firmware images, in build/site
make serve    # make site, then serve build/site on http://localhost:8000
make monitor  # serial console
```

`make site` writes `settings/firmware/manifest.json` next to the settings
page. It lists each image's version, size and CRC-32, and the page checks
every download against it. The page also works from a plain copy of `web/`,
for example `cd web && python3 -m http.server`. It then has no firmware to
install, and the Firmware panel says so.

`make upload` starts the bootloader itself, then unmounts the `TRINKEYBOOT`
drive before flashing over the serial port. That avoids macOS's "Disk Not
Ejected Properly" warning. It is tested on macOS; the Linux path (`udisksctl`)
is untested. On Windows, flash the `.uf2` file as in the
[Quick start](#quick-start).

Flash layout (256 KB): the UF2 bootloader occupies the first 8 KB, and the
firmware starts at `0x2000`. Settings live in the last 256-byte row, which
neither firmware updates nor the factory firmware touch, so they survive both.
An update is staged in the free flash between the end of the running firmware
and the settings row, which leaves room for images of about 210 KB.

## The website

The project's website is <https://maj7.ch/trrs-midi-pedal/>, built with
`make site`:

| Address | Page | Made from |
|---|---|---|
| `trrs-midi-pedal/` | Overview | this README, in `site/overview.html` |
| `trrs-midi-pedal/settings/` | Settings page | `web/` |
| `trrs-midi-pedal/settings/firmware/` | Both firmware images and `manifest.json` | `make build`, `make factory` |

The firmware is published there only: this repository holds the source and
the build scripts, with no compiled firmware, releases or GitHub Pages. The
settings page carries the firmware it was built with, so bump `FW_VERSION`
in `firmware/trrs_midi_pedal/config.h` whenever the firmware changes; the
page then shows a new version.

The site works under any path. Every page is a directory's `index.html`,
linked as the directory, and every link to the site itself is relative. In
the README, links to `https://maj7.ch/trrs-midi-pedal/...` become relative
links on the overview, and links to the repository's files go to GitHub.
`make site` checks the result with `tools/check_site.py`; the same script
checks a served copy when given its address:
`python3 tools/check_site.py https://maj7.ch/trrs-midi-pedal/`.

The settings page runs entirely in the browser. It talks to the MIDI device,
to the site it came from (for the firmware files), and to maj7.ch for its
stylesheet and its site header.

Both pages take maj7.ch's look and frame from two shared files:

- `https://maj7.ch/maj7.css` provides the dark base, the fonts and the
  `--maj7-*` colours. `site/site.css` (the page column, the tabs, the
  overview's text) and `web/style.css` (the settings page) build their
  colours from those variables, so a brand change reaches the pages without
  an edit here.
- `https://maj7.ch/maj7.js` defines the site header and footer,
  `<maj7-header>` and `<maj7-footer>`. Each page lists its breadcrumbs inside
  `<maj7-header>`. Both elements span the whole window, so the pages put
  their own width on `.page`, never on `<body>`.

Some rules for both files:

- Link them by their full URL, so that they also load when the site is
  served elsewhere (`make serve`, for example), where `/maj7.css` doesn't
  exist.
- Load `maj7.js` as a plain script in `<head>`: not `defer`, `async` or a
  module. The header then appears with the page, without a jump.
- Don't add `integrity=`: the files change in place, so a hash would soon
  stop matching.
- Never set the `--maj7-*` variables in this project's CSS.
- If maj7.ch can't be reached (offline, or blocked), the pages fall back to
  the browser's own dark colours, the breadcrumbs show as plain links, and the
  settings page stays usable.

## Project layout

```
firmware/trrs_midi_pedal/   Arduino sketch (Adafruit SAMD core, TinyUSB stack)
  trrs_midi_pedal.ino       USB setup, MIDI and serial I/O, status LED
  inputs.cpp                ADC, plug detection, pedal processing
  protocol.cpp              command parser, JSON replies
  config.cpp                settings storage
  update.cpp                firmware self-update (staging, checks, copy from RAM)
  flash.cpp                 flash layout and row writes
  neopixel.cpp              status LED driver
web/                        settings page (index.html, app.js, style.css)
site/                       the overview's template, the site's shared layout
factory/                    Adafruit's factory-test sketch (vendored, MIT)
tools/                      toolchain, safe upload, UF2 conversion, building the site
docs/protocol.md            SysEx and serial protocol
```

## Test status

Tested on real hardware (TRRS Trinkey with a macOS host):

- A normally-closed on/off sustain pedal through a TS-to-TRS adapter.
- Plugging and unplugging at the Trinkey.
- Polarity learning.
- Settings kept across a firmware update, and reset to defaults.
- The settings page in Chrome, end to end against the device.
- Firmware updates from the settings page and over MIDI: about 2 s, settings
  kept, no boot drive mounted. A damaged download and an image that is not a
  program for this board are both refused while the board keeps running.
- Restoring the factory firmware from the page, and returning from it with
  `make upload`.
- The page's install steps when no pedal is found, and its
  **Start the bootloader…** button in Chrome. The button was tested on the
  pedal firmware's serial port. The factory firmware restarts into the
  bootloader the same way, which `make upload` relies on.

Not yet tested:

- Losing power while an update is being copied into place.
- Dragging the `.uf2` onto `TRINKEYBOOT` by hand, and the
  **Start the bootloader…** button while the factory firmware runs.
- Continuous and expression pedals.
- Calibration with a moving pedal.
- Windows, Linux, iOS and Android hosts.
- Browsers other than Chrome.

Reports are welcome.

## License

MIT; see [LICENSE](LICENSE). The NeoPixel timing code is adapted from
CircuitPython (MIT).

The factory-test firmware in [factory/](factory/README.md) is Adafruit's
(MIT). Its built image includes the Adafruit NeoPixel library, which is
LGPL-3.0; the folder's README says where its source is and how to rebuild the
image.
