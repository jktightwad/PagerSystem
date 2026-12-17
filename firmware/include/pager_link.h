// Pager <-> base radio messages (ESP-NOW broadcast), shared by the base and pager firmware.
// Both include this one file, so they can't drift apart.
//
// Every message is broadcast and repeated by the sender (ESP-NOW broadcasts get no radio-level
// acknowledgement); the receiver ignores repeats by (sender boot id, sequence number).
// Messages are signed with HMAC-SHA256 (first 8 bytes) using PAGER_LINK_KEY, which must be
// identical on the base and every pager.
//
//   base  -> all   HEARTBEAT  every second: "the base is here, on this channel"
//   base  -> pager PAGE       repeated until the pager reports it (state ALERT/ACKED with that page id)
//   base  -> pager CANCEL     repeated a few times
//   base  -> pager SET_NUMBER repeated until the pager reports that number (number field)
//   pager -> base  STATUS     every 3 s and on every change: state, battery, dock, page id, link RSSI, IP
#pragma once
#include <Arduino.h>
#include <string.h>
#include "mbedtls/md.h"

namespace plink {

const uint32_t MAGIC = 0x50475232;          // "PGR2"; change if the layout below changes

enum MsgType : uint8_t { HEARTBEAT = 1, PAGE = 2, CANCEL = 3, STATUS = 4, SET_NUMBER = 5 };

// Pager states as reported to the base
enum PagerState : uint8_t { ST_DOCKED = 0, ST_IDLE = 1, ST_ALERT = 2, ST_ACKED = 3, ST_OUT_OF_RANGE = 4, ST_TEST = 5 };
inline const char* stateName(uint8_t s) {
  switch (s) {
    case ST_DOCKED: return "docked";
    case ST_IDLE: return "idle";
    case ST_ALERT: return "paging";
    case ST_ACKED: return "acknowledged";
    case ST_OUT_OF_RANGE: return "out of range";
    case ST_TEST: return "test";
    default: return "?";
  }
}

struct __attribute__((packed)) Msg {
  uint32_t magic;
  uint8_t  type;
  uint8_t  target[6];     // PAGE / CANCEL: the pager's MAC; otherwise zeros
  uint32_t boot;          // sender's random boot id
  uint32_t seq;           // sender's counter, +1 per message
  uint16_t pageId;        // PAGE / CANCEL: page number; STATUS: the page this pager last received
  uint8_t  state;         // STATUS: PagerState
  uint8_t  number;        // STATUS: pager number (1-15, 0 = not set); SET_NUMBER: the new number
  uint8_t  docked;        // STATUS: 1 on the dock
  uint16_t battMv;        // STATUS: battery millivolts
  int8_t   rssi;          // STATUS: signal of the base's last heartbeat at the pager
  uint8_t  fwMajor, fwMinor;
  uint8_t  channel;       // HEARTBEAT: the base's Wi-Fi channel
  uint32_t ip;            // STATUS: the pager's IP while it's on Wi-Fi (for updates), else 0
  uint8_t  sig[8];        // HMAC-SHA256(key, everything above), first 8 bytes
};

inline void sign(Msg& m, const char* key, uint8_t out[8]) {
  uint8_t full[32];
  const mbedtls_md_info_t* info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  mbedtls_md_hmac(info, (const uint8_t*)key, strlen(key), (const uint8_t*)&m, offsetof(Msg, sig), full);
  memcpy(out, full, 8);
}
inline void seal(Msg& m, const char* key) { sign(m, key, m.sig); }
inline bool verify(Msg& m, const char* key) {
  if (m.magic != MAGIC) return false;
  uint8_t s[8];
  sign(m, key, s);
  uint8_t diff = 0;
  for (int i = 0; i < 8; i++) diff |= s[i] ^ m.sig[i];   // constant time
  return diff == 0;
}

// Repeat / replay filter per sender: accept a new boot id, or a higher sequence number in the same boot.
// (A recorded message from an earlier boot could still be replayed once; acceptable for now.)
struct SeenFrom { uint8_t mac[6]; uint32_t boot; uint32_t seq; bool used; };
template <size_t N>
struct ReplayFilter {
  SeenFrom e[N] = {};
  bool fresh(const uint8_t mac[6], uint32_t boot, uint32_t seq) {
    SeenFrom* free_ = nullptr;
    for (auto& s : e) {
      if (s.used && memcmp(s.mac, mac, 6) == 0) {
        if (s.boot != boot || seq > s.seq) { s.boot = boot; s.seq = seq; return true; }
        return false;
      }
      if (!s.used && !free_) free_ = &s;
    }
    if (!free_) free_ = &e[0];                       // table full: reuse the first slot
    memcpy(free_->mac, mac, 6); free_->boot = boot; free_->seq = seq; free_->used = true;
    return true;
  }
};

inline String macStr(const uint8_t m[6]) {
  char b[18];
  snprintf(b, sizeof(b), "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
  return String(b);
}

}  // namespace plink
