// Settings for the whole pager system: every firmware in this project reads this one file.
// Copy it to secrets.h (same folder, firmware/include/) and fill it in.
// secrets.h is excluded from git: never commit real values.
#pragma once

// ---- Wi-Fi: the base and the pagers use the same network(s) ----
// The base joins the strongest one in range; pagers join one for over-the-air updates.
#define WIFI_NETWORKS { \
    {"office-network", "office-password"}, \
    {"home-network",   "home-password"}, \
}

// ---- Base ----
// Base's own hotspot, used when no listed network is in range (password at least 8 characters)
#define FALLBACK_AP_SSID  "PoolPager-Base"
#define FALLBACK_AP_PASS  "change-me-please"
// Name the base answers to on the network (http://<name>.local where mDNS works)
#define BASE_HOSTNAME     "poolpager"
// Admin login: only for admin functions on the base page (settings, page all / mute all, firmware upload).
// The page itself is open to everyone. (The old LOLIN pager firmware also uses it for its whole page.)
#define ADMIN_USER        "admin"
#define ADMIN_PASSWORD    "change-me-admin"
// Salt for hashing badge serial numbers before they are stored (changing it later invalidates badges)
#define BADGE_HASH_SALT   "replace-with-another-long-random-string"

// ---- Base and pagers ----
// Shared key that signs every pager <-> base message (any long random text)
#define PAGER_LINK_KEY    "pool-pager-test-key-change-me"
// Password for over-the-air pager uploads (PlatformIO: set PAGER_OTA_PASSWORD on your computer to the same)
#define OTA_PASSWORD      "change-me-ota"

// ---- Pagers ----
// 1 = stay on Wi-Fi whenever possible (default), 0 = only while docked (saves battery)
// #define WIFI_ALWAYS 0

// ---- Old test builds only ----
// alert_test: its network name (OTA upload target <name>.local)
#define PAGER_HOSTNAME    "pager-1"
