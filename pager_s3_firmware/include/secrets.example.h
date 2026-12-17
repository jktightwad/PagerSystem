// Copy this file to secrets.h (same folder) and fill it in.
// secrets.h is excluded from git: never commit real values.
// Without secrets.h the pager uses a built-in test key (the base does the same) and has no Wi-Fi
// (USB updates only).
#pragma once

// Shared key that signs every pager <-> base message: identical on the base (base_firmware secrets.h)
// and every pager. Any long random text.
#define PAGER_LINK_KEY "pool-pager-test-key-change-me"   // change it (same text on the base)

// Wi-Fi networks the pager may join, for over-the-air updates (tried one at a time). Use the same
// network as the base: once the pager knows the base's channel it only joins on that channel.
#define WIFI_NETWORKS { \
    {"office-network", "office-password"}, \
    {"home-network",   "home-password"}, \
}

// Password for over-the-air uploads (PlatformIO: set PAGER_OTA_PASSWORD on your computer to the same)
#define OTA_PASSWORD "change-me-ota"

// 1 = stay on Wi-Fi whenever possible (default), 0 = only while docked (saves battery)
// #define WIFI_ALWAYS 0
