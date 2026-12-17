# Base firmware (proof of concept)

PlatformIO project for the pool pager base. **Step 2: network + pager radio** (joins the
office Wi-Fi from a list in `secrets.h`, falls back to its own hotspot; sends the pager heartbeat
over ESP-NOW; its page lists the pagers it hears with **Page / Cancel** buttons). Queue, badge
reader and pager binding come next. Pager side: `pager_s3_firmware/`.

**Status: compiles; pager radio not yet tested with pagers.**

## Secrets
Same pattern as the Desktop Notifier:
1. Copy `include/secrets.example.h` to `include/secrets.h`.
2. Fill in the office SSID and shared password (`WIFI_NETWORKS`; several
   networks allowed, strongest in range wins), and change every
   `change-me` / `replace-with` value.
3. `include/secrets.h` is in `.gitignore`: it never goes to GitHub.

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
- `PAGER_LINK_KEY` in `secrets.h` must match the pagers' key (both default to the same test key).
- The page asks for the admin login (`admin` / `ADMIN_PASSWORD`) when one is set.
- If the office Wi-Fi drops for over a minute, the base rejoins; that blocks the heartbeat for a few
  seconds and can briefly trip the pagers' out-of-range alarm.
