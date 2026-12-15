# Adafruit factory-test firmware

The settings page can put this firmware back on the board ("Restore factory
firmware"). It is Adafruit's factory-test sketch for the TRRS Trinkey, most
likely what the board ran when it was new. It is not part of this project.

- **Source:** `TRRS_Trinkey_FactoryTest/TRRS_Trinkey_FactoryTest.ino`, copied
  unchanged from [Adafruit_Learning_System_Guides](https://github.com/adafruit/Adafruit_Learning_System_Guides/tree/3887691783dd111579b1c5cc030b5069da20d1b0/Factory_Tests/TRRS_Trinkey_FactoryTest),
  commit `3887691` (2024-05-17).
- **Licence:** MIT, © 2024 ladyada for Adafruit Industries (see the file's
  SPDX header).
- **Built with:** `make factory`, which uses the same board package as the pedal
  firmware plus the libraries below, kept in `.arduino/factory-user`:

  | Library | Version | Licence |
  |---|---|---|
  | Adafruit TestBed | 1.14.6 | MIT |
  | SdFat - Adafruit Fork | 2.3.103 | MIT |
  | Adafruit NeoPixel | 1.15.6 | LGPL-3.0 |

  The firmware image includes Adafruit NeoPixel, which is LGPL-3.0. Its source is
  at <https://github.com/adafruit/Adafruit_NeoPixel>; with the sketch and the
  recipe above you can rebuild the image against a modified copy of it.

## What it does

The board shows up as a USB keyboard (plus a serial port):

- LED red: no plug in the jack. LED green: a plug is in.
- With a plug in, the tip acts as **Space** and ring 1 as **Enter** whenever
  they touch the sleeve. A normally-closed sustain pedal therefore holds Space
  down until you press it.
- With no plug in, it prints an I²C bus scan on the serial port once a second.

## Getting the pedal firmware back

The factory firmware does not speak MIDI, so the settings page cannot reach
the board while it runs. To return to the pedal firmware, either:

- double-tap the board's reset button, so that the `TRINKEYBOOT` drive
  appears, and drag `trrs-midi-pedal.uf2` (linked from the settings page) onto
  it; macOS may then report that the disk was not ejected properly, which is
  harmless; or
- run `make upload` from a checkout of this repository.
