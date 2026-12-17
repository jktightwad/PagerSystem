// Copy this file to secrets.h (same folder) and change the key.
// secrets.h is excluded from git: never commit real values.
// Without secrets.h the pager uses a built-in test key (the base does the same), which is fine for a
// first test but lets anyone with this code talk to the pagers.
#pragma once

// Shared key that signs every pager <-> base message: identical on the base (base_firmware secrets.h)
// and every pager. Any long random text.
#define PAGER_LINK_KEY "pool-pager-test-key-change-me"   // change it (same text on the base)
