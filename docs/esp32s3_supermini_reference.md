# ESP32-S3 SuperMini – module reference

What we learned about the **ESP32-S3 SuperMini** module itself while designing the pool-table pager,
for use in other projects. Marked: **(measured)** = measured on our modules; **(datasheet)** /
**(Espressif docs)** = from the linked source; **(unverified)** = commonly stated but not checked by
us; **(estimate)** = our estimate.

## Chip and module
- SoC: **ESP32-S3FH4R2**: 4 MB flash and 2 MB PSRAM inside the chip package, dual-core Xtensa LX7,
  Wi-Fi 2.4 GHz + Bluetooth LE 5.
- **No 802.15.4 radio: no Thread or Zigbee on its own** (Espressif docs). Thread needs an ESP32-H2 or
  ESP32-C6, or one of those wired to the S3 as a radio co-processor.
- USB-C on the module, wired to the chip's native USB (GPIO19 / GPIO20). Programming and the serial
  monitor run over it; no separate USB-serial chip.
- Ceramic chip antenna at the end opposite the USB-C.
- On-board LiPo charger, chip marked **LTH7** (LTC4054-type linear charger) (unverified; charge
  current unknown). Charges a battery on the B+/B− pads from 5 V on the 5V pin / USB.
- A pad marked **BOOST** on the module: purpose unknown, we left it alone.
- On-board LED: GPIO48 on most SuperMini versions (unverified).

## Dimensions and pins (measured)
- PCB **24 × 18 mm**. The USB-C connector sticks out about **1.45 mm** past the short end.
- Antenna area: about **5 mm** at the other short end (estimate). Keep copper and metal away from it on
  any carrier board, on all layers.
- Two rows of **9 pins**, **2.54 mm pitch**, rows **15.25 mm apart** (centre to centre), first pin
  **1.75 mm from the USB end**. Edges are castellated: the module can be soldered flat onto pads or
  take pin headers.
- Pin order from the USB end:
  - **Row A:** 5V, GND, 3V3, GP13, GP12, GP11, GP10, GP9, GP8
  - **Row B:** TX, RX, GP1, GP2, GP3, GP4, GP5, GP6, GP7
- **B+ / B− battery pads** on the back: 2 mm pads, 1–3 mm from the USB end, centres about 1.83 mm
  either side of the module's centre line; **B+ is on the row A side**.
- Components on the back between about 3 and 12.4 mm from the USB end, near the centre line: a module
  soldered flat needs a cut-out (or clearance) in the carrier there. The antenna chip is about 2.1 mm
  thick.
- TX / RX are UART0 = GPIO43 / GPIO44 on the ESP32-S3 (datasheet default; not checked against this
  module's silkscreen).

## GPIO notes (ESP32-S3)
- **Strapping pins:** GPIO0 (BOOT button), GPIO3, GPIO45, GPIO46. Don't let external circuits pull
  them at reset. GPIO3 is on the module's pins.
- **ADC1 = GPIO1–GPIO10**: usable while Wi-Fi is on. **ADC2 = GPIO11–GPIO20**: shared with Wi-Fi,
  avoid for analog reads when the radio is in use. Use the calibrated reading
  (`analogReadMilliVolts()` in Arduino) and average several samples.
- GPIO19 / GPIO20 are the USB data lines (not on the pin rows).
- Everything else on the rows (GP1–GP13 except the above) worked for us as plain digital I/O, PWM
  (LEDC) and WS2812 data in the design (not all tested on hardware yet).

## Power behaviour (measured on our modules)
- **The 5V pin is not input-only.** Running from a battery on B+/B−, the module puts about **3.2 V out
  of its 5V pin with real current behind it** (3.24 V into a 1 kΩ load). If the 5V pin connects to
  an external supply or contacts (e.g. a charging dock), add reverse-current blocking.
  - A 1N5819 Schottky in series dropped about 0.44 V while charging (4.96 V in, 4.52 V at the pin);
    the module still charged with about 4.45 V at its 5V pin.
  - We used a **TI LM66100 ideal diode** instead (about 0.05 V drop, CE tied to VOUT for always-on
    reverse blocking; also blocks a reversed input, VIN rated to −6 V) (datasheet).
- B+ feeds the module's regulator and charger directly; a power switch belongs between the battery
  and B+. A small slide switch (SS12F44, rated 300 mA per listings) is too weak for the whole board
  current: we switch a P-MOSFET's gate with it instead.
- Charging through a P-MOSFET switch's body diode still partly works with the switch off (to roughly
  3.5 V) (estimate from the circuit, not measured).

## Current consumption (estimates, not measured on this module)
- Wi-Fi connected, power saving (modem sleep) on: about 30–45 mA for the module alone. An Espressif
  forum reply gives 33–47 mA at 80 MHz with both cores running.
- Wi-Fi or ESP-NOW with the radio listening continuously (power saving off): about 100–130 mA.
- Deep sleep: down to about 7 µA for the chip (datasheet); the module's regulator, charger and LED add
  to that (not measured).

## Radio notes
- **ESP-NOW** works directly between ESP32s, no router. When a device is also connected to Wi-Fi,
  ESP-NOW can only use **the access point's channel** (Espressif FAQ). Both ends must be on the same
  channel.
- ESP-NOW delivery isn't guaranteed (Espressif docs): use acknowledgements and retries.
- With Wi-Fi power saving on, one user reports **unicast ESP-NOW frames being lost while broadcasts
  still arrive** (esp32.com forum, unverified by us).
- **mDNS** lets a device answer at `name.local` when its IP changes (ESP-IDF mDNS component; Arduino
  `ESPmDNS`). Not every phone / network resolves `.local`.
- Range: only tested with an **ESP32-C3** SuperMini (a different chip, similar small board). In our
  home ESP-NOW trial it heard about 3–5 dB worse than a LOLIN32 Lite at the other end, possibly the
  small antenna (not proven); line of sight mattered most. Links were marginal at −85 to −96 dBm.

## Toolchain (Arduino / PlatformIO) – not yet tried on this module (unverified)
- Arduino IDE: board "ESP32S3 Dev Module", Flash Size 4 MB, PSRAM "QSPI PSRAM", USB CDC On Boot
  "Enabled" (so `Serial` goes to the USB-C port).
- PlatformIO: `board = esp32-s3-devkitc-1`, `board_upload.flash_size = 4MB`,
  `board_build.arduino.memory_type = qio_qspi`,
  `build_flags = -DARDUINO_USB_CDC_ON_BOOT=1 -DBOARD_HAS_PSRAM`, and a 4 MB partition table (with two
  app slots if you need OTA).
- If upload fails: hold BOOT (GPIO0) while plugging in USB, then upload.

## Sources
- ESP32-S3 datasheet (pins, ADC, strapping, current tables): https://documentation.espressif.com/esp32-s3_datasheet_en.html
- ESP-IDF OpenThread guide for ESP32-S3 (no 802.15.4 radio): https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-guides/openthread.html
- ESP-NOW API (ESP32-S3): https://docs.espressif.com/projects/esp-idf/en/v5.3.1/esp32s3/api-reference/network/esp_now.html
- Espressif ESP-NOW FAQ (channel must match the AP): https://docs.espressif.com/projects/esp-faq/en/latest/application-solution/esp-now.html
- ESP-IDF mDNS (ESP32-S3): https://docs.espressif.com/projects/esp-idf/en/v4.4.4/esp32s3/api-reference/protocols/mdns.html
- Forum, current at 80 MHz: https://esp32.com/viewtopic.php?p=103793
- Forum, ESP-NOW loss with power save: https://esp32.com/viewtopic.php?p=70762
- TI LM66100 ideal diode datasheet (SLVSEZ8): https://www.ti.com/lit/ds/symlink/lm66100.pdf
