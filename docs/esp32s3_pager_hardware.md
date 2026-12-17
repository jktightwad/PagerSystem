# Pager board (ESP32-S3) – hardware reference for firmware

Self-contained summary of the `pcb/pager_main` board (ordered from JLCPCB, Dec 2026) for writing the
pager firmware. The source of truth for every connection is `pcb/pager_main/design_main.py`; the
schematic is `pcb/pager_main/review/schematic.pdf`. Items marked **(unverified)** are not checked
against a datasheet or measured: confirm them on the real board before relying on them.

## 1. Board in one paragraph
54 × 48 mm, 2-layer. Top: ring of 16 addressable RGB LEDs, passive buzzer, small parts. Underneath:
an **ESP32-S3 SuperMini** module (ESP32-S3**FH4R2**: 4 MB flash, 2 MB PSRAM in the package, native
USB-C, chip antenna), soldered flat on castellated pads with its antenna at the board edge; a
slide switch, two JST-XH right-angle connectors (touch sensor, dock), battery and motor wire pads.
One 1S LiPo (500 mAh planned). Charges from the dock's pogo pins through the module's own charger.

## 2. GPIO map (what the firmware needs)

| GPIO | Net | Direction | Function | Notes |
|---|---|---|---|---|
| **GPIO1** | DOCK_SENSE | analog in (ADC1_CH0) | dock 5 V present | POGO5V ÷ 2 (R8/R9 100 kΩ, C2 100 nF). Docked ≈ 2.5 V, undocked ≈ 0 V |
| **GPIO2** | BAT_SENSE | analog in (ADC1_CH1) | battery voltage | VBAT ÷ 2 (R6/R7 100 kΩ, C1 100 nF). 4.2 V → 2.1 V, 3.0 V → 1.5 V. Reads 0 with the power switch off |
| **GPIO4** | TOUCH | digital in | touch sensor output (J1 pin 2) | sensor powered from 3V3; the LOLIN firmware treats it as active-high (`TOUCH_ACTIVE_HIGH 1`) **(unverified for this module)** |
| **GPIO5** | RING_IO | digital out | LED ring data | through R5 330 Ω to LED1 DIN; WS2812-style 800 kHz |
| **GPIO12** | BUZ_IO | PWM out | buzzer | R1 330 Ω to Q1 gate, R2 100 kΩ pull-down. **PWM only, never held high** (see §5) |
| **GPIO13** | MOT_IO | PWM out | vibration motor | R3 330 Ω to Q2 gate, R4 100 kΩ pull-down |

ADC: use ADC1 only (GPIO1–10 on the S3); ADC2 is shared with Wi-Fi. Use 11/12 dB attenuation and the
calibrated reading (`analogReadMilliVolts()` in Arduino). Average several samples (the LOLIN firmware
averages 32). The dividers are 100 kΩ/100 kΩ, so expect a small offset from the ADC's input
resistance: calibrate against a multimeter once.

### Spare pins (plated through-holes on the board, for later additions)
- Top-right arc: **GPIO7, GPIO6, GPIO3, RX, TX, 3V3, GND** (GND is the square pad).
- Bottom-right arc: **GPIO8, GPIO9, GPIO10, GPIO11, VBAT, 3V3, GND**.
- **GPIO3 is a strapping pin** on the ESP32-S3 (with GPIO0, 45, 46): don't let added hardware pull it
  at reset.
- TX/RX are the module's UART0 pins (GPIO43 / GPIO44 on the ESP32-S3) **(unverified on this module's
  silkscreen)**. Programming and the serial monitor normally go over the native USB-C instead.

### Test pads (underside, bare copper, labelled)
`1 2 4 5 12 13` = GPIO1, 2, 4, 5, 12, 13, in a row under "GPIO TEST".

### Module pin rows (seen from the module's USB end)
- Row A: 5V, GND, 3V3, GP13, GP12, GP11, GP10, GP9, GP8
- Row B: TX, RX, GP1, GP2, GP3, GP4, GP5, GP6, GP7
- B+ / B− battery pads on the module's back, reached through plated holes in the board.
- The SuperMini's own on-board LED is on GPIO48 on most SuperMini versions **(unverified)**.

## 3. Power
```
LiPo+ ─ P1 (BAT+) ─ Q3 AO3401A P-MOSFET ─ VBAT ─┬─ module B+ (module charger + 3.3 V regulator)
            gate pulled to BAT+ by R10 100k;    ├─ LED ring VDD (16 LEDs, 100 nF each, 2 × 47 µF bulk)
            SW1 grounds the gate = ON            ├─ buzzer +
                                                 └─ R6/R7 divider → GPIO2
Dock pogo 5V ─ J2 ─ POGO5V ─┬─ U2 LM66100 ideal diode ─ MOD5V ─ module 5V pin (charges the battery)
                            └─ R8/R9 divider → GPIO1
Module 3V3 ─┬─ touch sensor (J1)
            └─ motor + (P2), 3 V motor switched low-side by Q2
```
- Battery 3.0–4.2 V. **The LEDs need ≥ 3.5 V** (TZ2812 listing: 3.5–7.5 V): stop or dim LED use below
  about 3.5 V.
- Switch off: VBAT is disconnected (the ESP32 is off). The module's charger can still part-charge the
  battery through Q3's body diode (to roughly 3.5 V) while docked.
- U2 blocks back-feed from the module's 5 V pin to the dock contacts and protects against a reversed
  dock supply; it drops about 0.05 V.
- The LED ring is always powered while the switch is on: dark WS2812-type LEDs draw about 0.5–1 mA
  each (8–16 mA total) and the firmware cannot switch that off on this board revision.

## 4. LED ring
- 16 × TUOZHAN **TZ-5050S2RGB-5V-I4-H1** (TZ2812, WS2812-compatible), chained LED1 → LED16.
- **Colour order: GRB** (WS2812 default), confirmed on the first board with the `bench_s3` environment.
- Data is 3.3 V logic from GPIO5 through 330 Ω, with VDD up to 4.2 V. WS2812B accepts that
  (high ≥ 0.7 × VDD = 2.94 V at 4.2 V); the TZ2812 datasheet threshold isn't checked, but the ring ran
  correctly from 3.3 V data at VBAT ≈ 4.07 V on the first board.
- Planned brightness cap: 64/255 (worst case about 250 mA for all-white).
- Geometry (top view, board x to the right = the module's antenna end, y up; angle measured
  counter-clockwise from +x; radius 20.5 mm; **the chain runs clockwise**, 22.5° apart):

| LED | angle | clock position (top view) |
|---|---|---|
| LED1 | +19.75° | 2:21 |
| LED2 | −2.75° | 3:06 |
| LED3 | −25.25° | 3:51 |
| LED4 | −47.75° | 4:36 |
| LED5 | −70.25° | 5:21 |
| LED6 | −92.75° | 6:06 |
| LED7 | −115.25° | 6:51 |
| LED8 | −137.75° | 7:36 |
| LED9 | −160.25° | 8:21 |
| LED10 | −182.75° | 9:06 |
| LED11 | −205.25° | 9:51 |
| LED12 | −227.75° | 10:36 |
| LED13 | −250.25° | 11:21 |
| LED14 | −272.75° | 12:06 |
| LED15 | −295.25° | 12:50 |
| LED16 | −317.75° | 1:35 |

  How the board sits in the enclosure (which way is "up" for the user) isn't decided yet, so keep a
  configurable index offset (and direction) for animations.

## 5. Buzzer (BZ1)
- **Huaneng MLT-8530** (LCSC C94599), passive magnetic transducer: 16 Ω coil, resonant 2.7 kHz,
  rated 3.6 V (2.5–4.5 V), max 95 mA at 5 Vp-p 50 % square wave (datasheet). Fed from VBAT, switched
  low-side by Q1 (AO3400A), flyback diode D3 across it.
- Drive with **LEDC PWM, about 2.7 kHz, 50 % duty** for the loudest tone; other frequencies give other
  tones (melodies are fine). Volume: lower duty.
- **Never leave GPIO12 high**: the coil alone would draw about 260 mA DC at 4.2 V. Always end a tone
  with the pin low / duty 0. R2 keeps Q1 off during reset and boot.

## 6. Vibration motor
- 3 V coreless motor on the module's 3.3 V rail, switched low-side by Q2 (AO3400A), flyback D1.
  Current not measured yet.
- PWM on GPIO13 (the LOLIN firmware used `VIBE_STRENGTH 230/255`; with a 3.3 V supply on this
  board, 100 % duty is about 3.3 V on the motor). Design note: about 20 kHz PWM to keep it inaudible.
- Watch the 3.3 V regulator: motor start-up plus a Wi-Fi transmit peak both come from the module's
  regulator.

## 7. Dock and charging
- Dock contact: J2 (GND, 5 V) to the pogo pins. Docked = GPIO1 reads about 2.5 V (use a threshold
  around 1.5–2 V).
- The module's own charger (chip marked LTH7, LTC4054-type, **charge current unverified**) charges the
  battery from its 5V pin. There is no charge-status signal to a GPIO on this board; estimate charge
  state from the battery voltage (rises while charging, so read it with that in mind).

## 8. Radio plan (from `docs/design.md` and the planning discussion; not final)
- **Pager ↔ base: ESP-NOW** (no router, works without office Wi-Fi). Must be on the same Wi-Fi channel
  as the base; if the base sits on the office Wi-Fi, that is the access point's channel.
- Base: one ESP32 on the office Wi-Fi serving the web page; its address is shown as a **QR code** on a
  small screen (IP not static), mDNS name as a backup. Pagers re-scan channels 1–13 if they lose the
  base; the base logs channel changes. A separate radio-bridge ESP32 only if channel changes prove to
  be a problem.
- **Thread is not possible** on the ESP32-S3 (no 802.15.4 radio).
- Power (estimates, to be measured with an in-line meter): Wi-Fi connected with power saving on
  ≈ 40–65 mA total idle (≈ 160–260 mAh for 4 h off the dock: fits a 500 mAh battery); with power
  saving off ≈ 110–150 mA (does not last 4 h). ESP-NOW unicast may be missed while Wi-Fi power saving
  is on (forum report, unverified): use broadcasts with acknowledgement and retries, or test it.
- Pagers are off the dock at most 3–4 hours.

## 9. Toolchain notes (not tried on this module yet)
- The old LOLIN firmware is `firmware/src/old_pager/` (environment `old_pager_lolin`; PlatformIO, pioarduino platform = Arduino-ESP32 core
  3.x, Adafruit NeoPixel, WiFiManager, ElegantOTA) for the **LOLIN32 Lite** prototype. Its pins
  (ring 26, beeper 27, vibe 25, touch 4, dock ADC 34, battery ADC 35, board LED 22) must change to
  the map in §2.
- Likely PlatformIO settings for this module **(unverified)**: `board = esp32-s3-devkitc-1`,
  `board_upload.flash_size = 4MB`, `board_build.arduino.memory_type = qio_qspi`,
  `build_flags = -DARDUINO_USB_CDC_ON_BOOT=1 -DBOARD_HAS_PSRAM`, plus a 4 MB OTA partition table
  (two app slots + LittleFS).
- USB: native USB on GPIO19/20 (not broken out on the board). If an upload fails, hold BOOT (GPIO0)
  while plugging in.

## 10. First board bench test (Dec 2026, `bench_s3`, USB power, no battery)
- Unpowered resistance checks: all as designed (dividers 100 kΩ, pull-downs 100 kΩ, no shorts, D1 and Q3
  the right way round, buzzer coil 15.4 Ω, switch contacts OK).
- Powered from USB: module 5V 5.05 V, 3V3 3.285 V, no backfeed to the dock contacts (0.003 V), VBAT from
  the charger 4.08 V, battery pad 3.91 V with the switch off (through Q3's diode) and 4.078 V on.
- Firmware: VBAT read 4.07 V by the ADC (meter 4.08 V); dock sense 0.00 V undocked.
- LED ring: GRB order, all 16 lit, LED1 at about 2 o'clock in the top view, chain clockwise.
- Buzzer: works, loudest near 2.7 kHz, silent after each tone. Not very loud on USB alone; slightly louder with
  the battery fitted. Recheck in the enclosure (sound port).
- Battery fitted on the BATTERY pads: switch OFF = module off, VBAT 0.0 V; switch ON = runs. Charging from
  USB: battery 3.963 V at rest, 4.013 V once USB was plugged in (charger working; current not measured).
- Motor: works from GPIO13 PWM.
- Idle current on battery (bench-test sketch: CPU at full speed, Wi-Fi off, LEDs dark, readings once a second):
  **62.9 mA** (meter on the 10 A range between the BATTERY + pad and VBAT, switch off). That is about 6 h on
  ~350–400 mAh usable; Wi-Fi modes still to measure.
- Not yet tested: touch sensor, docking (5 V into the dock connector), charging current, current with Wi-Fi.

## 11. Open items to check on the first boards
1. LED colour order (done: GRB) and 3.3 V data at a full 4.2 V VDD (worked at 4.07 V).
2. Touch module output polarity.
3. ADC calibration for both dividers.
4. Buzzer loudness at 3.0–4.2 V and a comfortable duty.
5. Motor current and the 3.3 V rail during motor + Wi-Fi peaks.
6. Idle current in each radio mode (§8) and real off-dock runtime.
7. Charging current and time from the dock.
