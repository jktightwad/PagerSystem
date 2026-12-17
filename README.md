# Pool table pager

Queue pager system for the office pool table, similar to restaurant pagers.
ESP32 pagers talk to a touchscreen base over ESP-NOW (no Wi-Fi network needed),
charge on a stackable pogo-pin dock, and alert with light, buzzer and vibration.

## Layout
| Folder | What it is |
|---|---|
| `platformio.ini` | **One PlatformIO project for every firmware** (one environment each) |
| `firmware/src/<name>/` | The code for each environment |
| `firmware/include/secrets.h` | **Settings for everything** (Wi-Fi, passwords, radio key): copy `secrets.example.h` |
| `firmware/include/pager_link.h` | Pager <-> base radio messages |
| `pcb/` | Pager board (KiCad build scripts, JLCPCB files, review package) |
| `enclosure/` | 3D-printed parts (OpenSCAD) |
| `docs/` | Design notes, test plan, wiring, hardware reference, range results, prototype drawings |

## Building
Open the **PagerSystem** folder in VS Code with PlatformIO (pioarduino). Pick the environment in the
status bar (`env:...`), then Build / Upload. From a terminal: `pio run -e pager_s3 -t upload`.

| Environment | Board | What |
|---|---|---|
| `base_lolin` (default) | LOLIN32 Lite | Base: Wi-Fi, web page with the pagers, Page / Cancel, pager heartbeat |
| `base_c3` | ESP32-C3 SuperMini | Same, PN5180 on the alternative SPI pins |
| `pager_s3`, `pager_s3_ota` | ESP32-S3 pager board | Pager: paging, acknowledge, out-of-range alarm, Wi-Fi updates (USB / over Wi-Fi) |
| `pager_lolin`, `pager_lolin_ota` | LOLIN32 Lite prototype | Same pager firmware on the prototype |
| `bench_s3` | ESP32-S3 pager board | Bench test (serial menu) |
| `range_base_lolin` / `_c3` | | ESP-NOW range test, base end |
| `range_walker_lolin` / `_c3` / `_s3_pager` / `_s3_bare` | | ESP-NOW range test, walker end (phone page) |
| `alert_test_lolin`, `alert_test_lolin_ota` | LOLIN32 Lite prototype | Light / sound pattern test |
| `pn5180_test_lolin` / `_c3` / `_c3_alt_spi` | | PN5180 badge reader test |
| `ota_base_lolin` / `_c3`, `ota_pager_lolin` | | Update-from-base proof of concept |
| `old_pager_lolin`, `old_pager_lolin_ota` | LOLIN32 Lite | First LOLIN pager firmware (web page, light modes), kept for reference |

Each `firmware/src/<name>/` folder has a README where there's more to say.

## Libraries
PlatformIO installs them per environment (`lib_deps`):
- Adafruit NeoPixel (1.12+): pagers, bench and alert tests, range walker on the pager board
- PN5180 by playfultechnology (GPL-3.0): base and PN5180 test.
  Don't install ATrappmann's PN5180 library at the same time (same header name).
