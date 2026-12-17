# ESP-NOW range test

**Status: written but not yet compiled or tested.**

- **Base** (`range_base/`): stays where the real base will go. Currently the
  ESP32-C3 SuperMini (environment `range_base_c3`) or a LOLIN32 Lite (`range_base_lolin`), powered by a USB charger.
- **Walker**: a LOLIN32 Lite (environment `range_walker_lolin`)
  carried around, powered by a LiPo or USB power bank. **No laptop needed**:
  it runs its own Wi-Fi hotspot with a live results page for your phone.

Both sketches must use the same `CHANNEL` and `USE_LR_MODE` values.

## Setup
1. In PlatformIO select `range_base_c3` (or `range_base_lolin`),
   Clean, Upload.
2. Select `range_walker_lolin`, Clean, Upload.
3. Power both. On your phone, join Wi-Fi **PoolQueue-Range** (password
   **pooltable**) and open **http://192.168.4.1**. Your phone may warn that
   the network has no internet; stay connected anyway.
4. With both boards side by side the page should show ~100% (green).

The walker's onboard LED stays lit while the base is answering. The base LED
flashes once per ping it hears.

## Pager board antenna check (ESP32-S3 board, Dec 2026)
Goal: see whether the pager board (copper, LEDs, buzzer above the module) weakens the S3 module's antenna.
- Walker = the **pager board**: select the **`range_walker_s3_pager`** environment, Upload.
  Run it on its battery, switch ON, USB unplugged. **LED1 of the ring** is the status light: **green** while the
  base answers, **red** when it doesn't. Results page and CSV as below.
- Base = the same base as before (`range_base_c3` or `range_base_lolin`), at the same place as the earlier
  trial, so results compare with the LOLIN32 walker's.
- Best comparison (A/B): repeat the same spots with a **bare ESP32-S3 SuperMini** (not on a board) as the
  walker, environment `range_walker_s3_bare`. It has no status light: watch the phone page. Same spots, same way of
  holding it, same base. If the pager board reads within a few dB of the bare module, the board isn't
  blocking the antenna.
- Hold the walker the way the pager will be carried (LEDs up), not wrapped in a hand.

## Procedure
1. Base at its real location, ideally raised (shelf/wall height).
2. At each test spot: **stand still ~15 s**, type a spot name, tap **Record**.
3. Include the farthest desks, spots behind walls, kitchen/meeting rooms.
4. Repeat the worst spots with `USE_LR_MODE 1` in **both** sketches.
5. Optional: repeat with another `CHANNEL` (e.g. 6 or 11) on **both**, in case
   office Wi-Fi is busy on channel 1.
6. Tap **Download results (CSV)** and send the file (or a screenshot).

Results are kept in memory only: they're lost if the walker resets or its
battery dies, so download before switching it off.

Loss shown is raw (no retries). The real system retries until acknowledged,
so occasional loss is fine; long runs of NO CONTACT are not. The phone's own
Wi-Fi traffic to the walker shares the channel, so results err on the
cautious side.

| Answered | RSSI | Meaning |
|---|---|---|
| ~100% | above -70 | Solid |
| 90-100% | -70 to -80 | Fine (retries cover it) |
| below ~80% or NO CONTACT | below about -85 | Unreliable spot |

The SuperMini has a small onboard antenna. If results are poor, repeat with a
LOLIN32 as the base before blaming ESP-NOW.

## Results
- `docs/range_results/2026-12_pager_board_walker.csv`: pager board (ESP32-S3, `range_walker_s3_pager`) as the walker, home
  trial, channel 1, LR off. Strong in the same room (about −53 dBm, 95 %) and through one opening (about −76 dBm,
  93 %); marginal to failing through several walls or outdoors (−88 to −96 dBm, 0–88 %). Both directions read
  within 0.2 dB of each other on average. No same-spot reference from a bare module yet, so this doesn't on its
  own show whether the board weakens the antenna.
- `docs/range_results/2026-12_run2_walker_unrecorded.csv`: second home run (walker type not recorded). Shows the same
  edge-of-range swings (gate 28 % then 0 %, wetbike 11 % then 78 % on back-to-back recordings).
