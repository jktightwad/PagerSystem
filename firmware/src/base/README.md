# Base firmware (proof of concept)

PlatformIO project for the pool pager base. **Step 2: network + pager radio** (joins the
office Wi-Fi from a list in `firmware/include/secrets.h`, falls back to its own hotspot; sends the pager heartbeat
over ESP-NOW; its page lists the pagers it hears with **Page / Cancel** buttons). Queue, badge
reader and pager binding come next. Pager side: `firmware/src/pager/`.

**Status: compiles; pager radio not yet tested with pagers.**

## Settings (one file for the whole system)
Copy `firmware/include/secrets.example.h` to `firmware/include/secrets.h` and fill it in (Wi-Fi network(s),
the base's hotspot password, the admin password; change every `change-me` / `replace-with` value). The
pagers read the same file. It's in `.gitignore`: it never goes to GitHub.

## Build
Environments `base` (LOLIN32 Lite, the default) and `base_c3` (ESP32-C3 SuperMini, PN5180 on MISO 0 /
MOSI 1 / SCK 4 / NSS 7 / BUSY 3 / RST 10). The serial monitor shows which network it joined and its IP
address. Open `http://<that IP>/` from a PC or phone on the same network.

## Pager radio
- Heartbeat every second on the base's Wi-Fi channel (set by the office access point, or channel 1 on
  the base's own hotspot). Pagers find the channel by themselves.
- `PAGER_LINK_KEY` (in `firmware/include/secrets.h`, used by the base and the pagers alike) signs the messages.
- The page is open to everyone on the network (queue, registering, paging the next players). Only admin
  functions (settings, page all / mute all, firmware upload; not built yet) will ask for `ADMIN_USER` /
  `ADMIN_PASSWORD`.
- If the office Wi-Fi drops for over a minute, the base rejoins; that blocks the heartbeat for a few
  seconds and can briefly trip the pagers' out-of-range alarm.
