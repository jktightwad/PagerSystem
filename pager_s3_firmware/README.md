# Pager firmware: ESP32-S3 pager board

Firmware for the custom pager board (`pcb/pager_main`). First field-test version: paging, acknowledge and
the out-of-range alarm, talking to `base_firmware` over ESP-NOW. **Compiles; not yet run on the board.**

## Upload
1. Optional: copy `include/secrets.example.h` to `include/secrets.h` and set `PAGER_LINK_KEY` (the same
   text in the base's `secrets.h`). Without it both use the same built-in test key.
2. Open this folder (`pager_s3_firmware`) in PlatformIO, plug the pager in by USB, Upload.
3. Serial Monitor: type `n3` then Enter to make it pager 3 (saved on the pager). `i` shows its status.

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
- ESP-NOW only; the pager doesn't join any Wi-Fi network. It finds the base's channel by itself
  (steps through channels 1-13 until it hears the heartbeat) and remembers it.
- The radio listens all the time (no power saving yet): expect more current than the 63 mA bench idle,
  so off-dock time is shorter than the final target. Measure it during the test.

## Serial commands (type, then Enter)
`n1`..`n15` set the pager number, `i` info, `t` self test, `a` fake page, `o` fake out of range
(lift the pager first; it recovers on the next heartbeat), `h` help.
