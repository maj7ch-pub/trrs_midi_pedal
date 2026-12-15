# Configuration protocol

The firmware takes short text commands and answers in JSON. The commands
reach it in two ways, and the same commands work on both:

- **MIDI System Exclusive**, used by the settings page in `web/`.
- **The USB serial console** (`make monitor`, or any terminal at 115200 baud).

The device answers on the transport the command arrived on.

## Framing

### SysEx

```
F0 7D 54 50 01 <command, 7-bit ASCII> F7
```

| Bytes   | Meaning                                                   |
|---------|-----------------------------------------------------------|
| `F0`    | SysEx start                                               |
| `7D`    | Manufacturer ID reserved for non-commercial/educational use |
| `54 50` | `T` `P`: identifies this device's messages                |
| `01`    | Protocol version                                          |
| …       | Command text, e.g. `get` or `set tip.cc 11`               |
| `F7`    | SysEx end                                                 |

Replies use the same header, with the reply text in place of the command.
Messages with a different header are ignored, and so are commands longer than
396 characters.

Example: `get` is sent as `F0 7D 54 50 01 67 65 74 F7`.

### Serial console

Send one command per line, ended by CR or LF; lines can be up to 159 characters.
The console echoes what you type and supports backspace, so you can use it
from a terminal by hand. Each reply is one line ending in CR LF.

Do not open the port at **1200 baud**. On this board, closing the port at
1200 baud is the request to reboot into the bootloader.

## Commands

Commands and names are case-insensitive. Arguments are separated by spaces.

| Command | Reply | Effect |
|---------|-------|--------|
| `get` | `cfg` | Report all settings. |
| `set <input>.<field> <value>` | `cfg` | Change one input setting (see below). |
| `set led <0–100>` | `cfg` | Status LED brightness in percent; 0 turns it off. |
| `set detect on\|off` | `cfg` | Plug detection (see the README). |
| `cal <input> start` | `cfg` | Start learning the pedal's travel. |
| `cal <input> stop` | `cfg` or `err` | Store the learned travel and switch `range` to `cal`. Fails if the reading moved less than 64 counts. |
| `cal <input> cancel` | `cfg` | Stop calibrating and keep the old settings. |
| `mon on\|off` | `mon` / `ok` | Start or stop the live monitor stream (see below). |
| `resend` | `ok` | Send every enabled input's current value again. |
| `save` | `ok` or `err` | Write the settings to flash now. Saving also happens on its own 1.5 s after the last change. |
| `defaults` | `cfg` | Restore the factory settings. |
| `fw` | `fw` | Report the state of a firmware update. |
| `fw begin <size> <crc32>` | `fw` or `err` | Start receiving a firmware image (see [Firmware update](#firmware-update)). |
| `fw data <offset> <base64>` | `fw` or `err` | One piece of the image. |
| `fw finish` | `fw` or `err` | Check the image, then install it and restart. |
| `fw abort` | `fw` | Forget the image received so far. |
| `help` or `?` | text | List the commands, as plain multi-line text rather than JSON. |

`<input>` is `tip`, `ring1` or `ring2`. Booleans accept `on`/`off`, `1`/`0` and
`true`/`false`.

### Input fields

| Field | Values | Default (tip, ring1, ring2) | Meaning |
|-------|--------|-----------------------------|---------|
| `en` | `on`, `off` | on, on, off | Send MIDI for this contact. |
| `ch` | 1–16 | 1, 1, 1 | MIDI channel. |
| `cc` | 0–127 | 64, 64, 67 | Controller number. |
| `mode` | `auto`, `continuous`, `switch` | auto | `switch` sends only the released and pressed values. `continuous` sends values in between in proportion to travel. `auto` behaves as a switch until the pedal rests between 15 % and 85 % of its travel for 60 ms. From then on it is continuous, until the pedal is re-plugged or the input's `mode`, `pol`, `range` or calibration changes. |
| `pol` | `auto`, `normal`, `inverted` | auto | `normal`: pressing pulls the contact to the sleeve (a normally-open switch). `inverted`: pressing opens the contact (a normally-closed switch). `auto`: the position at plug-in counts as released, and the direction is learned from the first clear movement. With `range cal`, `auto` instead uses which half of the calibrated travel the rest position is in. |
| `range` | `auto`, `cal` | auto | Where the ends of the travel come from. `auto` learns them from the readings since plug-in, `cal` uses `cmin`/`cmax`. |
| `lo` | 0–127 | 0 | Value sent when released. |
| `hi` | 0–127 | 127 | Value sent when fully pressed. `lo` may be greater than `hi` to invert the output. |
| `cmin`, `cmax` | 0–4095 | 0, 4095 | Calibrated ends of the travel, as raw readings. Normally set by `cal`. |

When `en`, `ch`, `cc` or `lo` changes, the input first sends its released value
on the old channel and controller, so nothing (a held sustain, say) is left
hanging on the old routing. It then sends its current value on the new routing.

## Replies

Every reply is one JSON object with a type field `t`.

### `cfg`: settings

```json
{"t":"cfg","fw":"0.2.0","rst":"software","updmax":213504,"led":30,"detect":1,"store":1,"plug":1,
 "in":[{"id":"tip","en":1,"ch":1,"cc":64,"mode":"auto","pol":"auto","range":"auto",
        "lo":0,"hi":127,"cmin":0,"cmax":4095}, …]}
```

| Field | Meaning |
|-------|---------|
| `fw` | Firmware version. |
| `rst` | Why the board last restarted: `software` (firmware update or bootloader request), `button`, `power`, `brownout`, `watchdog` or `unknown`. |
| `updmax` | Largest firmware image, in bytes, that `fw begin` accepts. Missing in 0.1.0, which cannot update itself. |
| `led`, `detect` | As set with `set led` and `set detect`. |
| `store` | 1 if settings can be saved to flash. |
| `plug` | 1 while a pedal is detected (always 1 with plug detection off). |
| `in` | One object per input, in the order tip, ring1, ring2, with the fields above. |

### `mon`: live readings

```json
{"t":"mon","plug":1,"us":392,"up":125,"in":[[10,0,0,1,0,0,0,0],[4062,0,0,0,0,0,0,0],[9,0,-1,0,0,0,0,0]]}
```

| Field | Meaning |
|-------|---------|
| `plug` | Pedal detected. |
| `us` | Longest input-processing pass since the previous frame, in µs. Passes run every millisecond. |
| `up` | Seconds since the board started. |
| `in` | One array per input: `[raw, position, sent, dir, continuous, calibrating, calLo, calHi]`. |

- `raw`: the contact's reading, 0 (shorted to the sleeve) to 4095 (open).
- `position`: pedal travel in per mille, 0 (released) to 1000 (fully pressed).
- `sent`: the last CC value sent, or −1 if none has been sent since the input
  was reset.
- `dir`: 0 while the direction is still unknown; −1 when pressing lowers the
  reading (contact closes); +1 when pressing raises it (contact opens).
- `continuous`: 1 once an `auto`-mode input has switched to continuous.
- `calibrating`, `calLo`, `calHi`: 1 while calibrating, and the lowest and
  highest readings seen so far.

After `mon on` the device sends a frame every 50 ms.

- **SysEx:** monitoring stops by itself 3 s after the last `mon on`. A client
  has to repeat `mon on` (the settings page does so every second), so a closed
  browser tab does not leave the device streaming.
- **Serial:** monitoring continues until `mon off`.

### `fw`: firmware update state

```json
{"t":"fw","state":"receiving","size":40108,"next":2560,"max":213504}
```

| Field | Meaning |
|-------|---------|
| `state` | `idle`, `receiving` or `verified`. |
| `size` | Size of the image being received, in bytes (0 when idle). |
| `next` | Offset of the next piece the device expects. |
| `max` | Largest image that fits (the same as `updmax` in `cfg`). |

### `ok` and `err`

```json
{"t":"ok"}
{"t":"err","msg":"cc must be 0..127"}
```

## Firmware update

The settings page installs firmware with these commands, over SysEx. They also
work on the serial console, but `fw data` needs the longer SysEx command
limit.

1. `fw begin <size> <crc32>`: `size` is the image length in bytes. `crc32` is
   the image's CRC-32 in hex, the common variant used by zip and zlib
   (reflected polynomial `EDB88320`, initial value and final XOR `FFFFFFFF`).
   The image is a raw program as linked for address `0x2000`, without the
   bootloader: the `.bin`, not the `.uf2`. Any earlier unfinished image is
   dropped. Errors: `image too small`, `image too large (at most N bytes)`.
2. `fw data <offset> <base64>`, for offsets 0, 256, 512 and so on in order.
   Each piece is 256 bytes, base64-encoded (344 characters); the last piece
   may be shorter. The device writes each piece to flash and reads it back
   before replying. The reply's `next` is the offset to send next. Errors:
   `expected offset N` (the piece is not the next one; send piece N),
   `chunk must be N bytes of base64`, `no update in progress`,
   `flash write failed`, and `not a program for this board` (for piece 0,
   whose first two words must be a stack pointer in RAM and a reset address
   inside the image).
3. `fw finish` checks the CRC-32 and the first two words again. If they are
   correct, it replies with `"state":"verified"`. 200 ms later, the device
   disconnects from USB, installs the image and restarts. Errors:
   `image incomplete`, `checksum mismatch`.

After `not a program for this board`, `flash write failed` or
`checksum mismatch`, the device has dropped the image: start again with
`fw begin`. After the other errors, send the right command and carry on.
`fw abort` drops the image. Nothing is installed without `fw finish`, so an
abandoned transfer (a closed tab, a pulled cable) leaves the running firmware
as it is, and the next `fw begin` starts over.

How the device installs the image:

- The pieces are stored in the free flash between the end of the running
  firmware and the settings row (`0x3FF00`). The running firmware stays
  untouched until `fw finish`.
- The image is copied to `0x2000` by a routine running from RAM, with
  interrupts off. That routine erases the image's first row before anything
  else and writes it last. Until the copy is complete, the bootloader
  therefore finds no valid program, and if power is lost it stays in its
  bootloader (the `TRINKEYBOOT` drive) instead of starting half a program.
- The bootloader (`0x0000`–`0x1FFF`) and the settings row are never written.
- The image does not have to be this project's firmware: any program built
  for this board at `0x2000` installs the same way. The settings page uses
  this to restore Adafruit's factory-test firmware.

## MIDI output

Each enabled input sends Control Change messages (`Bn cc value`) on its channel
whenever its value changes. The device also re-sends every value when a host
connects, after a pedal is plugged in, after settings change, and on `resend`.
When the pedal is unplugged, every input sends its released value.
