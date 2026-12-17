# Base firmware (proof of concept)

PlatformIO project for the pool pager base. **Step 2: network + pager radio** (joins the
office Wi-Fi from a list in `shared/pager_secrets.h`, falls back to its own hotspot; sends the pager heartbeat
over ESP-NOW; its page lists the pagers it hears with **Page / Cancel** buttons). Queue, badge
reader and pager binding come next. Pager side: `pager_s3_firmware/`.

**Status: compiles; pager radio not yet tested with pagers.**

## Settings (one file for the whole system)
1. Copy `shared/pager_secrets.example.h` to `shared/pager_secrets.h` (in the `shared` folder at the top of
   the repository).
2. Fill in the Wi-Fi network(s), the base's hotspot password and the admin password, and change every
   `change-me` / `replace-with` value. The pagers read the same file.
3. `shared/pager_secrets.h` is in `.gitignore`: it never goes to GitHub.

## Build
Open this folder in PlatformIO. Environments:
- `esp32c3_supermini_alt_spi`: SuperMini base, PN5180 MISO 0 /
  MOSI 1 / SCK 4 / NSS 7 / BUSY 3 / RST 10.
- `lolin32_lite` (default): LOLIN32 Lite as the base (better antenna than the C3 SuperMini).

The serial monitor shows which network it joined and its IP address. Open
`http://<that IP>/` from a PC or phone on the same network.

## Pager radio
- Heartbeat every second on the base's Wi-Fi channel (set by the office access point, or channel 1 on
  the base's own hotspot). Pagers find the channel by themselves.
- `PAGER_LINK_KEY` (in `shared/pager_secrets.h`, used by the base and the pagers alike) signs the messages.
- The page asks for the admin login (`admin` / `ADMIN_PASSWORD`) when one is set.
- If the office Wi-Fi drops for over a minute, the base rejoins; that blocks the heartbeat for a few
  seconds and can briefly trip the pagers' out-of-range alarm.
