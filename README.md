# Outback Gauge

A round gauge pod for a 2025 Subaru Outback 2.4 turbo, built on the Waveshare
ESP32-S3-Touch-LCD-1.46B. It reads live engine data from a Bluetooth LE OBD-II
adapter.

![Gauge pages](docs/preview.png)

## Hardware

- **Waveshare ESP32-S3-Touch-LCD-1.46B**: ESP32-S3R8, 412×412 round SPD2010 display
- **BLE OBD-II adapter**: OBDLink CX recommended; any ELM327-compatible adapter that
  speaks **Bluetooth LE** should work (the ESP32-S3 can't do classic Bluetooth)
- USB-C power from the car's console port. No battery: a hot parked car is hard on LiPos.
- **Case**: printable two-piece case and a console-tray mount in
  [`tools/case`](tools/case/README.md), for the widened-cover-glass version of the board.

## Pages

The gauges cycle on their own every 3 seconds (adjustable, or off, on the
settings page). **Tap** stops the cycling on the gauge in front of you (it stays off until you turn it back on); with it off, a tap goes to the next gauge. **Double tap** turns auto-rotate on or off
(the status line says which, and the page stays where it was). Boost, oil temperature, intake air, speed and rpm carry a thin white needle at the highest
reading since the last reset, and battery one at the lowest (the status line
says "PEAK" or "LOW" with the number). They start over every time the gauge powers up. **Press and hold** (about half a second) anywhere to switch between the dark theme and the white one (white background, black numbers and needles); it is saved, and the Wi-Fi page has the same checkbox. **Swipe up or down** for a brighter or dimmer screen (5, 20, 40, 60, 80 or 100%). The dots along the bottom show where you are. The Wi-Fi page chooses which
gauge the screen starts on (or "the last one I tapped to") and which gauges are
shown at all (an Alert tick per gauge switches its warning off, so it only turns red and never pulls the screen over; a hidden gauge can still come up when it warns, if you tick that option), and the order they come in: drag a row by its grip (the dotted handle at the front of its name), then save. The BOOT button does the same from the bench — a
short press moves to the next page, holding it opens Wi-Fi — but
it has no hole in the case: it sits under one of the magnet pads. Everything
it does is also a touch gesture.

| Page | Source |
|---|---|
| Boost (psi, vacuum below 0) | PID 0x0B manifold pressure minus PID 0x33 baro |
| Coolant (°F) | PID 0x05 |
| Oil temperature (°F) | PID 0x5C, which this car reports |
| Intake air (°F) | PID 0x0F |
| Altitude (ft) | PID 0x33 barometric pressure, turned into height with the standard atmosphere. Carries a peak needle. The car updates its barometer slowly, so weather shifts it a few hundred feet |
| Fuel economy (mpg) | Speed divided by fuel use: PID 0x5E fuel rate, or PID 0x10 air flow turned into fuel if the car has no 5E. Eased over a second or two; blank when stopped. Not every car reports either, and this one is untested |
| Speed (mph) | PID 0x0D, converted from km/h; carries a peak needle |
| Tachometer (rpm) | PID 0x0C; carries a peak needle |
| Fuel (%) | PID 0x2F tank level, smoothed; warns below a set level. Not every car reports it, and this one is untested |
| Clinometer (°) | The board's accelerometer. Roll is the dial, with white needles at the furthest lean each way; pitch is the window in the middle, with white lines at the furthest nose up and down. Park level and use **Set clinometer level** on the Wi-Fi page once |
| Turn rate (°/s) | The board's gyroscope, resolved onto the car's vertical by the same **Set clinometer level** calibration. Left of centre is a left turn; white needles hold the sharpest turn each way. The chip's zero drifts with temperature, so it is retrained whenever the rate is small — standing still or straight down a road — and the dial settles on zero by itself. No warning: one would pull the screen over mid-corner |
| Cornering (g) | The board's accelerometer with gravity taken out, read across the car. Right of centre is a right-hand corner, the way the turn rate reads, and white needles hold the hardest each way |
| Acceleration (g) | The same, read along the car: right of centre is pulling away, left is braking. Gravity is taken from the **Set clinometer level** attitude, because an accelerometer cannot tell gravity from acceleration — so a slope leaks into both g readings, about 0.09 g for every five degrees of tilt, and the clinometer beside them is what tells you the road is tilted |
| Battery (V) | `ATRV`, measured by the adapter; works with the engine off |

**Faults.** Every ten seconds the gauge asks the engine computer (read only, it never clears anything) whether the check-engine light is on and which fault codes are stored (PID 0x01, then service 03). Every half minute it also asks for pending codes (service 07, problems seen but not yet bad enough to light the light) and asks the transmission computer (0x7E1, if the car has one that answers) for its stored and pending codes. A stored code brings up a full-screen red CHECK ENGINE with the codes, like P0301, and any pending ones underneath; a code that is only pending shows an amber CODE PENDING. A tap or the BOOT button dismisses it and a small tag stays on the dial. A different code, or one returning after it cleared, brings the full screen back. Faults kept by other modules (ABS, airbags, EyeSight) aren't read. It isn't a gauge, so it has no row on the settings page.

**Press and hold for two seconds** on any of these opens the Wi-Fi settings page and starts the
access point. Hold two seconds on that page to stop it and go back. It isn't in the
rotation.

The page on screen gets polled as fast as the adapter answers. Everything else
is polled in rotation every 400 ms.

## Settings over Wi-Fi

Warning thresholds, backlight and the auto-rotate timing are edited from a web
page the gauge serves itself, so retuning them doesn't need a reflash.

Press and hold for two seconds on any gauge. The page says "Wi-Fi starting..."
for a few seconds, then shows the network's name, password and address; join it
from a phone and the form should open on its own, or go to `http://192.168.4.1`.
Saved values live in NVS and survive a reboot.

The access point is deliberately not always on, and while it is up the OBD link
is not merely idle but gone: the gauge tears the BLE stack down and puts it back
afterwards, and the gauge's status line says "Radio lent to the settings page"
meanwhile. That is what the few seconds of "Wi-Fi starting..." are. Wi-Fi and
BLE share the one 2.4 GHz radio, and they also share the internal DRAM: an
access point needs about 47 KB of it and BLE sits on some 70 KB, which between
them is more than the chip has to give. With both up, `wifi_softap_start` runs
out of memory and aborts the chip from inside Wi-Fi's own task, where no error
check of ours can catch it. Nothing is lost by handing the radio over, since the
gauge cannot read the car over a radio that is serving a web page. It shuts
itself off ten minutes after the last request; a long press stops it sooner.

Everything applies the moment you save except rotating the picture, which LVGL
only reads when the display driver is registered, so the page offers a reboot
button for that one. `src/config.h` still holds all of these values, but they
are now the factory defaults a never-configured gauge starts with — once you
save, the saved copy wins until you hit "Restore defaults".

## Settings over USB

The same settings, from a terminal, with the gauge plugged into a computer. No
radio, so the OBD link keeps its airtime and the car can stay connected while
you retune a threshold.

```bash
pio device monitor
```

Type `help`. The commands are `get`, `set`, `pages`, `status`, `wifi`, `level`,
`defaults` and `reboot`; `get` on its own lists every setting, and `get <name>`
adds what it means and the range it is held to. A `set` is clamped, saved and in
force before the next line — the same path the web form takes, so the two agree.

```
> set coolant 225
coolant = 225
> set shown -altitude
shown = 0x3DFF  Boost, Coolant, Oil temperature, Intake air, Battery, Speed, Tachometer, Fuel, Clinometer, Fuel economy, Turn rate, Cornering, Acceleration
> set start fuel
start = Fuel
```

Settings and gauges can be shortened to any beginning that fits only one of
them (`set cool 225`), and gauges can be given by number — `pages` lists them.
Masks take `all`, `none`, a list, or `+gauge` / `-gauge` to change one without
naming the rest. `order` wants all fourteen gauges, once each.

`status` prints the firmware, why it last restarted, uptime, free memory,
battery volts, the OBD link with every reading and how old it is, stored fault
codes, everything the motion sensor reads, and whether the access point is up. `wifi on` starts that
access point without reaching for the screen.

The console is in `src/console.cpp` and reads the same `Settings` struct the web
page does; `SERIAL_CONSOLE 0` in `src/config.h` leaves it out. It cannot change
the compile-time values — the adapter name hints, `DISPLAY_MOUNT_DEG`, the tilt
constants, the access point's own name — those still want an edit and a reflash.

## Build and flash

Uses the same PlatformIO platform as `sensecap-camera-viewer` (pioarduino,
Arduino core 3.1.0).

```bash
pio run -e outback_gauge -t upload
```

Bench test without the car or adapter (fake but plausible data):

```bash
pio run -e outback_gauge_sim -t upload
```

Just the settings page, on any ESP32-S3 with Wi-Fi — a SenseCAP Indicator, a
bare devkit — with no display, touch or BLE compiled in. Lets the form be
used and debugged before the gauge hardware exists; every save comes back out
over serial:

```bash
pio run -e webconfig_probe -t upload && pio device monitor
```

If an upload won't start, hold BOOT while plugging in USB.

Serial output (`pio device monitor`) logs the adapter it finds, its banner,
and which BLE service it picked. The same port
carries the settings console above; its replies and the log share the screen,
and the gauge echoes what you type because the monitor doesn't.

Attach the monitor *before* resetting if you want the boot lines. The USB-C
port is the S3's native USB, so the host has not enumerated it yet when
`setup()` runs and everything it prints — the expander and touch
addresses — is gone before anything is listening. A plain power-up gets you
nothing until the first `[BAT]` line ten seconds later.

## Preview the UI on a Mac

`tools/preview/build.sh` compiles `src/ui.cpp` and LVGL with clang and renders
every page to `docs/preview.png`, so layout changes can be checked without
flashing. Run `pio run` once first so LVGL is downloaded.

`tools/webpreview/build.sh` does the same for the settings form: it compiles the
real `src/webpage.cpp` and writes `docs/settings-page.html` to open in a browser.
Needs no LVGL and no board.

`tools/consoletest/build.sh` runs the real `src/console.cpp` against a stub
gauge: it types a script of commands at it, prints the transcript, and checks
what the settings ended up as. Also needs no board.

## Update the firmware over Wi-Fi

Once a build with the update page is on the gauge, a new one doesn't need USB:

```bash
~/.platformio/penv/bin/pio run -e outback_gauge && tools/ota/export.sh
```

That copies the image to `dist/outback-gauge-<date>.bin`. Get it onto the phone
(AirDrop, iCloud Drive), join the gauge's Wi-Fi, and under **Firmware** at the
bottom of the settings page choose the file and tap twice on **Update firmware**.
The gauge restarts onto the new build; the page's "Build:" line says which one is
running. A file that isn't a firmware image for this chip is refused and the
running firmware is left alone. An image that loads but then crashes at start-up
is not rolled back, so that one needs USB.

## Test gesture detection on a Mac

`src/gesture.h` has no hardware dependencies, so tap, hold and long-press
detection can be checked with simulated finger movements:

```bash
clang++ -std=c++17 -Isrc tools/gesture-test/gesture_test.cpp -o /tmp/gesture_test && /tmp/gesture_test
```

## How it works

- `src/display.cpp`: Arduino_GFX drives the SPD2010 over QSPI (pins from
  Arduino_GFX's own `WAVESHARE_ESP32_S3_LCD_1_46` definition). LVGL renders
  into a full-frame canvas in PSRAM that is pushed whole, which sidesteps the
  SPD2010's x-alignment rules for partial writes.
- `src/obd.cpp`: scans for an adapter whose name matches `OBD_NAME_HINTS`,
  picks the first non-standard GATT service with a notify and a write
  characteristic (UUIDs differ by brand), then speaks ELM327:
  `ATE0 ATL0 ATS0 ATH0 ATAT1 ATSP6`, falling back to `ATSP0`. Requests use the
  reply-count suffix (`010B1`) so the adapter answers without waiting out its
  timeout. Runs on its own task on core 0.
- `src/touch.cpp`: SPD2010 touch controller at I2C 0x53, ported from
  Espressif's `esp_lcd_touch_spd2010`. The controller boots into a BIOS state
  and each poll walks it toward point-reporting mode, then reads the first
  finger. `src/gesture.h` turns those reports into taps and long presses.
- `src/board.cpp`: power latch (GPIO7), TCA9554 expander for the panel and
  touch resets, backlight PWM (GPIO5), battery ADC (GPIO8, ×3 divider).
- `src/settings.cpp`: the runtime copy of everything the web page can change,
  stored in NVS as one versioned blob. The web server runs on its own task, so
  it stages a whole struct and the UI task swaps it in between frames rather
  than editing fields underneath a running redraw.
- `src/webconfig.cpp`: the access point, a captive-portal DNS responder and the
  HTTP server, all on a task of their own. Request handling is a far deeper call
  path than anything else here; sharing the loop stack with it is what corrupted
  the display in `sensecap-camera-viewer`. Stopping the AP also drops the Wi-Fi
  stack so its RAM goes back to BLE and LVGL.
- `src/webpage.cpp`: the form's markup, split from the server so the Mac
  renderer can build it.

## Hardware status

Confirmed on the board. Every guess in `src/config.h` turned out right, so
the mount and touch mapping are fixed:

- **Expander**: TCA9554 answers at 0x20, and the panel and touch resets work.
- **Touch**: present and reporting at boot. Taps land where they should.
- **Screen orientation**: right way up with `DISPLAY_MOUNT_DEG` 90.
- **Settings Wi-Fi**: the access point comes up and the form saves, with BLE
  running on the same radio — the one thing the bench build couldn't prove.

Still open:

- **OBDLink CX pairing**: assumed to need no PIN or bonding. If it connects
  but never answers, it may need BLE security enabled. Not tried in the car yet,
  so it is the only part of this that is still a guess.

## Next

- Subaru CVT fluid temperature (mode 22 request to the transmission module; the PID needs finding)
- Overheat alarm on the speaker (PCM5101 over I2S)
