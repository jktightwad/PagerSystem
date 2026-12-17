# Pager firmware: ESP32-S3 pager board

Firmware for the custom pager board (`pcb/pager_main`). First field-test version: paging, acknowledge and
the out-of-range alarm, talking to the base over ESP-NOW, with over-the-air updates. Builds for the
S3 board and the LOLIN32 Lite prototype. **Compiles; not yet run on either.**

## Builds
| Environment | Hardware | Upload |
|---|---|---|
| `pager_s3` | ESP32-S3 pager board (`pcb/pager_main`) | USB |
| `pager_s3_ota` | same | over Wi-Fi |
| `pager_lolin` | LOLIN32 Lite prototype pager (`docs/pager_wiring.md`: active buzzer, pins 26/27/25/4/34/35) | USB |
| `pager_lolin_ota` | same | over Wi-Fi |

Pick the environment in PlatformIO's status bar (or the project tasks list) before Upload.

## First upload (USB)
1. Settings come from the one file for the whole system: `firmware/include/secrets.h` (copy
   `firmware/include/secrets.example.h`). Without it: built-in test key, no Wi-Fi.
2. Plug the pager in by USB, choose `pager_s3` or `pager_lolin`, Upload.
3. Give it a number: on the base page press **Number** on its row (admin login), or in the Serial Monitor
   type `n3` then Enter. The number is saved on the pager and its network name becomes
   `poolqueue-pager-3` straight away. `i` shows its status, Wi-Fi and IP.

## Updates over Wi-Fi
- After first joining Wi-Fi each power-up, the pager shows its IP as an open Wi-Fi network named
  **PoolQueue-Pager3-192-168-1-90** (number, then IP with dashes) for 3 minutes.
- The pager joins Wi-Fi whenever it can (`WIFI_ALWAYS`; set it to 0 in `firmware/include/secrets.h` for docked-only) and
  shows its IP on the base page and in `i`.
- **While charging** (on the dock, or a computer on the S3's USB) Wi-Fi comes first: the pager stays on the
  network for updates even if the base is on another channel (no alarm can go off while charging).
- **Off the dock** the base link comes first: the pager only joins Wi-Fi on the base's channel, and if it
  hears no base on the network's channel within 8 s it drops Wi-Fi for a minute to find the base.
- Best: put the base and the pagers on the same network and access point (with a mesh router or extenders,
  units can be on different channels).
- To upload: set `upload_port` in `platformio.ini` (`poolqueue-pager-<number>.local`, or the IP), set the
  `PAGER_OTA_PASSWORD` environment variable on your computer to `OTA_PASSWORD` from `firmware/include/secrets.h`, choose `pager_s3_ota` or
  `pager_lolin_ota`, Upload. The ring fills blue while it receives, then it restarts.

## What it does
| Situation | Light | Sound / vibration |
|---|---|---|
| On the dock | faint red, slow pulse while charging, steady when full | - |
| Lifted | red charge gauge for 3 s, then a dim **blue** blip every 5 s while the base is in range | - |
| Lifted, base never found since power-up | dim **red** blip every 5 s | - |
| Paged | green spinning light, faster after 30 s | beeps + vibration; **tap = acknowledge** |
| Acknowledged | blue fill, then dim steady blue until docked or cancelled | chirp |
| **Out of range** (no base heartbeat for 15 s, off the dock, after being in range) | red strobe for 20 s, then a 3 s burst every 15 s; red double blink in between | two-tone siren + vibration pulses with the strobe. **Tap = mute** (lights keep going) |
| Back in range | triple green flash | chirp-chirp |

Docking always ends a page or alarm. The timings are constants at the top of `src/main.cpp`.

## Radio
- ESP-NOW to the base. The pager finds the base's channel by itself (steps through channels 1-13 until it
  hears the heartbeat) and remembers it.
- The radio listens all the time and Wi-Fi stays on: expect well over the 63 mA bench idle (estimate
  110-150 mA), so off-dock time is a few hours. Measure it during the test.

## Serial commands (type, then Enter)
`n1`..`n15` set the pager number, `i` info, `t` self test, `a` fake page, `o` fake out of range
(lift the pager first; it recovers on the next heartbeat), `h` help.
