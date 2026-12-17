// Settings for the whole pager system: every firmware in this project reads this one file.
// Copy it to secrets.h (same folder, firmware/include/) and fill it in.
// secrets.h is excluded from git: never commit real values.
#pragma once

// ---- Wi-Fi (optional) ----
// The base is normally set up through its open "PoolQueue-Base" hotspot (pick the network on a phone;
// it's saved on the base). Networks listed here are tried too, and the pagers use them for updates.
#define WIFI_NETWORKS { \
    {"office-network", "office-password"}, \
    {"home-network",   "home-password"}, \
}

// ---- Base ----
// Name of the base's open setup hotspot (only up when it can't join a network)
// #define SETUP_AP_SSID  "PoolQueue-Base"
// Name the base answers to on the network (http://<name>.local where mDNS works)
#define BASE_HOSTNAME     "poolqueue-base"
// Admin login: only for admin functions on the base page (settings, page all / mute all, firmware upload).
// The page itself is open to everyone. (The old LOLIN pager firmware also uses it for its whole page.)
#define ADMIN_USER        "admin"
#define ADMIN_PASSWORD    "change-me-admin"
// Salt for hashing badge serial numbers before they are stored (changing it later invalidates badges)
#define BADGE_HASH_SALT   "replace-with-another-long-random-string"

// ---- Base and pagers ----
// Shared key that signs every pager <-> base message (any long random text)
#define PAGER_LINK_KEY    "poolqueue-test-key-change-me"
// Password for over-the-air pager uploads (PlatformIO: set PAGER_OTA_PASSWORD on your computer to the same)
#define OTA_PASSWORD      "change-me-ota"

// ---- Pagers ----
// 1 = stay on Wi-Fi whenever possible (default), 0 = only while docked (saves battery)
// #define WIFI_ALWAYS 0

// ---- Old test builds only ----
// alert_test: its network name (OTA upload target <name>.local)
#define PAGER_HOSTNAME    "poolqueue-pager-1"
