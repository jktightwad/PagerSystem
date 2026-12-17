# Base firmware (proof of concept)

Firmware for the pool pager base. **Step 2: network + pager radio** (joins the office Wi-Fi,
set up through its open PoolQueue-Base hotspot; sends the pager heartbeat
over ESP-NOW; its page lists the pagers it hears with **Page / Cancel** buttons). Queue, badge
reader and pager binding come next. Pager side: `firmware/src/pager/`.

**Status: compiles; pager radio not yet tested with pagers.**

## First start: choose the network
If the base can't join a network (first start, or the saved network is gone), it opens an **open hotspot
"PoolQueue-Base"** for 5 minutes, then retries. Join it from a phone (a setup page opens, or browse to
192.168.4.1), pick the office network, enter its password, Save. The base remembers it and rejoins by itself.
Networks listed in `firmware/include/secrets.h` (optional) are tried too.

## Finding it on the network
Once per power-up, after joining Wi-Fi, the base shows its IP as an open Wi-Fi network named
**PoolQueue-Base-192-168-1-87** (its IP with dashes) for 3 minutes: read it from any phone's Wi-Fi list,
then open `http://<that IP>/`. Also printed on the serial monitor; `http://poolqueue-base.local` where the
network allows it. The pagers do the same (**PoolQueue-Pager3-...**) after first joining Wi-Fi.

## Settings (optional)
`firmware/include/secrets.h` (copy `secrets.example.h`): admin password, the radio key shared with the
pagers, extra Wi-Fi networks. The base also builds without it (built-in test key, no admin password).

## Build
Environments `base_lolin` (LOLIN32 Lite, the default) and `base_c3` (ESP32-C3 SuperMini, PN5180 on MISO 0 /
MOSI 1 / SCK 4 / NSS 7 / BUSY 3 / RST 10). The serial monitor shows which network it joined and its IP
address. Open `http://<that IP>/` from a PC or phone on the same network.

## Pager radio
- Heartbeat every second on the base's Wi-Fi channel (set by the office access point, or channel 1 on
  the base's own hotspot). Pagers find the channel by themselves.
- `PAGER_LINK_KEY` (in `firmware/include/secrets.h`, used by the base and the pagers alike) signs the messages.
- The page is open to everyone on the network (queue, registering, paging the next players). Only admin
  functions ask for `ADMIN_USER` / `ADMIN_PASSWORD`: today that is **Number** (give a pager its number,
  1-15; the base keeps resending it for 30 s until the pager confirms, and refuses a number another
  pager seen in the last 10 minutes already has). Settings, page all / mute all and firmware upload
  are not built yet.
- If the office Wi-Fi drops for over a minute, the base rejoins; that blocks the heartbeat for a few
  seconds and can briefly trip the pagers' out-of-range alarm.
