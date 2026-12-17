// PoolQueue pager firmware, first field-test version. Two builds (platformio.ini):
//   s3_pager      the ESP32-S3 pager board (pcb/pager_main)
//   lolin_pager   the LOLIN32 Lite prototype pager (docs/pager_wiring.md: active buzzer, other pins)
//
// Wi-Fi: the pager joins a network from secrets.h whenever it can (WIFI_ALWAYS 0: only on the dock)
// and accepts over-the-air uploads (ArduinoOTA, PlatformIO env *_ota). It reports its IP to the base,
// which shows it on its page. The base link comes first: see "Wi-Fi" below.
//
// Radio: ESP-NOW to the base. The base broadcasts a heartbeat every second; the pager finds the base's
// channel by itself (scans channels 1-13) and reports its status. Wi-Fi (updates) as described below.
// Messages: firmware/include/pager_link.h. Hardware: docs/esp32s3_pager_hardware.md.
//
// Behaviour (lights use only pure red / green / blue, docs/design.md):
//   On the dock      faint red: slow pulse while charging, steady when full
//   Lifted, linked   red charge gauge for 3 s, then a dim blue blip every 5 s ("in range, waiting")
//   Lifted, never    dim red blip every 5 s ("looking for the base")
//     found the base
//   Paged (your turn) green spinning light, beeps, vibration; faster after 30 s. A tap acknowledges.
//   Acknowledged     blue fill + chirp, then dim steady blue until docked (or the base cancels)
//   OUT OF RANGE     no heartbeat for OOR_AFTER_MS while off the dock, after having been in range:
//                    alarm burst (red strobe + siren + vibration pulses) for OOR_FIRST_MS, then a short
//                    burst every OOR_REPEAT_MS and a red double blink every 3 s in between.
//                    A tap mutes the sound and vibration (lights keep flashing) until back in range.
//   Back in range    chirp-chirp + triple green flash, then back to what it was doing
//
// Serial (115200, USB): n<1-15> set pager number, i info, t self test, a fake page, o fake out of
// range, h help.
//
// STATUS: compiles (pioarduino 55.03.36 / Arduino-ESP32 3.3.6); not yet run on the board.

#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_random.h>
#include <Preferences.h>
#include <ArduinoOTA.h>
#include <Adafruit_NeoPixel.h>
#include "pager_link.h"

// Settings for the whole system: firmware/include/secrets.h (copy firmware/include/secrets.example.h)
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef PAGER_LINK_KEY
#warning "No firmware/include/secrets.h: using the built-in test key (must match the base) and no Wi-Fi"
#define PAGER_LINK_KEY "poolqueue-test-key-change-me"
#endif

#define FW_MAJOR 0
#define FW_MINOR 6

#if defined(BOARD_LOLIN)
// ---- Pins: LOLIN32 Lite prototype (docs/pager_wiring.md) ----
#define BOARD_NAME     "LOLIN32"
#define PIN_DOCK_ADC  34
#define PIN_BATT_ADC  35
#define PIN_TOUCH      4
#define TOUCH_ACTIVE_HIGH 1
#define PIN_RING      26
#define PIN_BUZZER    27
#define BUZZER_ACTIVE  1             // active buzzer: plain on/off (its own tone)
#define PIN_MOTOR     25
#define MOTOR_DUTY   230             // ~3 V on the 3.3 V rail, as the old pager firmware
#define PIN_BOARD_LED 22             // on-board LED, kept off (active low)
#else
// ---- Pins: ESP32-S3 pager board (pcb/pager_main/design_main.py) ----
#define BOARD_NAME     "S3"
#define PIN_DOCK_ADC   1
#define PIN_BATT_ADC   2
#define PIN_TOUCH      4
#define TOUCH_ACTIVE_HIGH 1          // not yet checked with the real touch module
#define PIN_RING       5
#define PIN_BUZZER    12
#define BUZZER_ACTIVE  0             // passive buzzer: PWM tones only, never DC
#define PIN_MOTOR     13
#define MOTOR_DUTY   255             // 3 V motor on the 3.3 V rail
#endif

#ifndef OTA_PASSWORD
#define OTA_PASSWORD ""
#endif

// ---- Tuning ----
#define RING_LEDS        16
#define MAX_BRIGHTNESS   64          // global cap (battery, LED current)
#define DIVIDER_RATIO    2.0f
#define DOCKED_VOLTS     3.0f        // dock input (after the /2 divider, scaled back) above this = docked
const uint32_t LINK_LOST_MS   = 15000;   // no heartbeat this long = out of range (range tests: edge spots flicker)
const uint32_t SCAN_AFTER_MS  = 5000;    // start looking on other channels after this long without a heartbeat
const uint32_t SCAN_DWELL_MS  = 1200;    // per channel (heartbeat is every 1 s)
const uint32_t STATUS_EVERY_MS = 3000;
const uint32_t OOR_FIRST_MS   = 20000;   // first full alarm
const uint32_t OOR_REPEAT_MS  = 15000;   // then a burst every ...
const uint32_t OOR_BURST_MS   = 3000;    // ... this long
const uint32_t GAUGE_MS       = 3000;

Adafruit_NeoPixel ring(RING_LEDS, PIN_RING, NEO_GRB + NEO_KHZ800);   // GRB confirmed on the board
Preferences prefs;
uint8_t pagerNumber = 0;
uint32_t bootId;
uint32_t txSeq = 0;
const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// ======================= Inputs =======================
float readVolts(int pin) {
  uint32_t sum = 0;
  for (int i = 0; i < 16; i++) sum += analogReadMilliVolts(pin);
  return sum / 16.0f * DIVIDER_RATIO / 1000.0f;
}
float battVolts() { return readVolts(PIN_BATT_ADC); }
bool onDockRaw() { return readVolts(PIN_DOCK_ADC) > DOCKED_VOLTS; }
bool touchedRaw() { return digitalRead(PIN_TOUCH) == (TOUCH_ACTIVE_HIGH ? HIGH : LOW); }
int batteryPercent() { return constrain((int)((battVolts() - 3.3f) / (4.15f - 3.3f) * 100.0f), 0, 100); }

// dock and battery are read a few times a second, not every loop
bool docked = false;
float vbatCache = 0;
void sampleInputs() {
  static uint32_t last = 0;
  static uint8_t dockVotes = 0;
  if (millis() - last < 200) return;
  last = millis();
  vbatCache = battVolts();
  bool d = onDockRaw();
  // debounce: 3 readings in a row (0.6 s) before the dock state changes
  if (d != docked) { if (++dockVotes >= 3) { docked = d; dockVotes = 0; } }
  else dockVotes = 0;
}

// ======================= Outputs =======================
uint32_t buzzFreq = 0;
void buzz(uint32_t freq) {              // 0 = silent
  if (freq == buzzFreq) return;
  buzzFreq = freq;
#if BUZZER_ACTIVE
  digitalWrite(PIN_BUZZER, freq ? HIGH : LOW);   // active buzzer makes its own tone
#else
  if (freq) { ledcChangeFrequency(PIN_BUZZER, freq, 8); ledcWrite(PIN_BUZZER, 128); }
  else ledcWrite(PIN_BUZZER, 0);                  // passive: PWM only, never DC
#endif
}
bool motorOn = false;
void motor(bool on) {
  if (on == motorOn) return;
  motorOn = on;
  ledcWrite(PIN_MOTOR, on ? MOTOR_DUTY : 0);
}
uint32_t rgb(uint8_t r, uint8_t g, uint8_t b) { return ring.Color(r, g, b); }
void ringFill(uint32_t c) { ring.fill(c); ring.show(); }
void quiet() { buzz(0); motor(false); }

// ======================= Radio =======================
struct RxItem { plink::Msg m; uint8_t src[6]; int8_t rssi; };
QueueHandle_t rxQueue;
uint8_t channel = 1;            // the radio's channel right now
uint8_t baseChannel = 1;        // the base's channel, as the base reports it in its heartbeat
uint8_t baseMac[6] = {0};
bool everLinked = false;
uint32_t lastHeartbeatMs = 0;
int8_t lastHbRssi = 0;
uint32_t lastHopMs = 0;
plink::ReplayFilter<4> replay;
uint8_t myMac[6];

void onRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (len != sizeof(plink::Msg)) return;
  RxItem it;
  memcpy(&it.m, data, sizeof(plink::Msg));
  memcpy(it.src, info->src_addr, 6);
  it.rssi = info->rx_ctrl ? info->rx_ctrl->rssi : 0;
  xQueueSend(rxQueue, &it, 0);           // handled in loop()
}

void setChannel(uint8_t ch) {
  channel = ch;
  esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
}

void radioBegin() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_ps(WIFI_PS_NONE);        // keep listening (power saving can miss broadcasts)
  baseChannel = channel = prefs.getUChar("ch", 1);
  setChannel(channel);
  if (esp_now_init() != ESP_OK) Serial.println("ESP-NOW init failed");
  esp_now_register_recv_cb(onRecv);
  esp_now_peer_info_t p = {};
  memcpy(p.peer_addr, BROADCAST, 6);
  p.channel = 0;                        // = the current channel
  p.ifidx = WIFI_IF_STA;
  esp_now_add_peer(&p);
  WiFi.macAddress(myMac);
  rxQueue = xQueueCreate(16, sizeof(RxItem));
}

bool linkUp() { return everLinked && millis() - lastHeartbeatMs < LINK_LOST_MS; }
uint8_t hbStreak = 0;           // heartbeats since the link was last lost (back in range needs 3)
uint32_t connectFxStart = 0;    // first contact after power-up: green flash + chirp-chirp, once

bool wifiBusy();
// Not hearing the base: step through the channels (stays put while heartbeats arrive, and while
// joined to Wi-Fi on the dock: then the access point sets the channel)
void channelHunt() {
  if (wifiBusy()) return;
  if (millis() - lastHeartbeatMs < SCAN_AFTER_MS && everLinked) return;
  if (millis() - lastHopMs < SCAN_DWELL_MS) return;
  lastHopMs = millis();
  setChannel(channel % 13 + 1);
}

// ======================= Pager states =======================
enum Mode { M_DOCKED, M_IDLE, M_ALERT, M_ACKED, M_OOR, M_BACK, M_TEST };
const char* MODE_NAMES[] = {"Docked", "Idle", "Your turn", "Acknowledged", "OUT OF RANGE", "Back in range", "Self test"};
Mode mode = M_DOCKED;
Mode resumeMode = M_IDLE;     // after "back in range"
uint32_t modeSince = 0;
uint16_t currentPage = 0;     // page id last received (0 = none)
bool oorMuted = false;

uint8_t reportedState() {
  switch (mode) {
    case M_DOCKED: return plink::ST_DOCKED;
    case M_ALERT: return plink::ST_ALERT;
    case M_ACKED: return plink::ST_ACKED;
    case M_OOR: return plink::ST_OUT_OF_RANGE;
    case M_TEST: return plink::ST_TEST;
    default: return plink::ST_IDLE;
  }
}

void sendStatus();
uint32_t burstUntil = 0;      // after a change, send the status several times

void setMode(Mode m) {
  if (m == mode) return;
  Serial.printf("[%lu] %s -> %s\n", (unsigned long)(millis() / 1000), MODE_NAMES[mode], MODE_NAMES[m]);
  mode = m; modeSince = millis();
  quiet();
  ring.clear(); ring.show();
  if (m != M_OOR) oorMuted = false;
  burstUntil = millis() + 600;
  sendStatus();
}

void sendStatus() {
  plink::Msg m = {};
  m.magic = plink::MAGIC; m.type = plink::STATUS;
  m.boot = bootId; m.seq = ++txSeq;
  m.pageId = currentPage;
  m.state = reportedState();
  m.number = pagerNumber;
  m.docked = docked;
  m.battMv = (uint16_t)(vbatCache * 1000);
  m.rssi = lastHbRssi;
  m.fwMajor = FW_MAJOR; m.fwMinor = FW_MINOR;
  m.ip = WiFi.status() == WL_CONNECTED ? (uint32_t)WiFi.localIP() : 0;
  plink::seal(m, PAGER_LINK_KEY);
  esp_now_send(BROADCAST, (const uint8_t*)&m, sizeof(m));
}

void statusLoop() {
  static uint32_t last = 0, lastBurst = 0;
  if (millis() < burstUntil && millis() - lastBurst > 150) { lastBurst = millis(); sendStatus(); return; }
  if (millis() - last >= STATUS_EVERY_MS) { last = millis(); sendStatus(); }
}

void setNumber(uint8_t n);  // defined below (Touch section)

void handleRx() {
  RxItem it;
  while (xQueueReceive(rxQueue, &it, 0) == pdTRUE) {
    plink::Msg& m = it.m;
    if (!plink::verify(m, PAGER_LINK_KEY)) continue;               // wrong key / not ours
    if (m.type == plink::STATUS) continue;                         // another pager
    if (!replay.fresh(it.src, m.boot, m.seq)) continue;           // repeat
    if (m.type == plink::HEARTBEAT) {
      bool wasUp = linkUp();
      memcpy(baseMac, it.src, 6);
      if (millis() - lastHeartbeatMs > 3000) hbStreak = 0;          // a gap: count again
      if (hbStreak < 255) hbStreak++;
      lastHeartbeatMs = millis();
      lastHbRssi = it.rssi;
      // Use the channel the base says it's on: channels overlap, so close to the base its heartbeat can
      // also be heard while listening on a neighbouring channel
      uint8_t bc = (m.channel >= 1 && m.channel <= 13) ? m.channel : channel;
      if (bc != baseChannel && everLinked) Serial.printf("Base is on channel %d\n", bc);
      baseChannel = bc;
      if (!wifiBusy() && channel != baseChannel) setChannel(baseChannel);
      if (!everLinked) { Serial.printf("Base found: channel %d (%d dBm)\n", baseChannel, it.rssi); connectFxStart = millis(); }
      everLinked = true;
      if (prefs.getUChar("ch", 0) != baseChannel) prefs.putUChar("ch", baseChannel);
      if (!wasUp) sendStatus();
      continue;
    }
    if (memcmp(m.target, myMac, 6) != 0) continue;                 // for another pager
    if (m.type == plink::SET_NUMBER) {
      if (m.number >= 1 && m.number <= 15 && m.number != pagerNumber) setNumber(m.number);
      continue;
    }
    if (m.type == plink::PAGE && m.pageId != currentPage) {
      currentPage = m.pageId;
      Serial.printf("Paged (page %u)\n", currentPage);
      if (mode == M_OOR || mode == M_BACK) resumeMode = M_ALERT;
      else setMode(M_ALERT);
      burstUntil = millis() + 600;
    } else if (m.type == plink::CANCEL && m.pageId == currentPage) {
      if (mode == M_ALERT || mode == M_ACKED) { Serial.println("Page cancelled by the base"); setMode(docked ? M_DOCKED : M_IDLE); }
    }
  }
}

extern bool otaStarted;
extern String hostName;
void otaSetup();
// New pager number (from the base, or the serial n command): saved, and the network name follows
void setNumber(uint8_t n) {
  pagerNumber = n;
  prefs.putUChar("num", n);
  hostName = "poolqueue-pager-" + String(n);
  Serial.printf("Pager number set to %u (network name %s)\n", n, hostName.c_str());
  if (otaStarted) { ArduinoOTA.end(); otaStarted = false; if (WiFi.status() == WL_CONNECTED) otaSetup(); }
  burstUntil = millis() + 600;
  sendStatus();
}

// ======================= Touch =======================
bool tStable = false, tRaw = false;
uint32_t tRawMs = 0;
void touchLoop() {
  bool r = touchedRaw();
  if (r != tRaw) { tRaw = r; tRawMs = millis(); }
  if (r == tStable || millis() - tRawMs < 30) return;
  tStable = r;
  if (!tStable) return;                                            // act on press
  if (mode == M_ALERT) { Serial.println("Acknowledged"); setMode(M_ACKED); }
  else if (mode == M_OOR && !oorMuted) { oorMuted = true; quiet(); Serial.println("Out-of-range alarm muted"); burstUntil = millis() + 600; }
}

// ======================= Light / sound patterns (non-blocking) =======================
// patterns that only redraw on change: force a redraw whenever the mode (re)starts
bool newEpoch(uint32_t& seen) { if (seen != modeSince) { seen = modeSince; return true; } return false; }

void runDocked() {
  static uint32_t epoch = 0;
  static int lastV = -1;
  if (newEpoch(epoch)) lastV = -1;
  bool full = vbatCache >= 4.15f;
  int v = 20;
  if (!full) { uint32_t t = (millis() - modeSince) % 3000, tri = t < 1500 ? t : 3000 - t; v = 4 + tri * 24 / 1500; }
  if (v != lastV) { lastV = v; ringFill(rgb(v, 0, 0)); }
}

void runIdle() {
  static uint32_t epoch = 0;
  static int last = -1;
  if (newEpoch(epoch)) last = -1;
  uint32_t t = millis() - modeSince;
  // 3 = charge gauge (first GAUGE_MS after lifting), 1 = blue blip (in range), 2 = red blip (base not found), 0 = dark
  int want = t < GAUGE_MS ? 3 : ((t % 5000) < 120 ? (linkUp() ? 1 : 2) : 0);
  if (want == last) return;
  last = want;
  if (want == 3) {
    int lit = (batteryPercent() * RING_LEDS + 99) / 100;
    ring.clear();
    for (int i = 0; i < lit; i++) ring.setPixelColor(i, rgb(120, 0, 0));
    ring.show();
  } else ringFill(want == 1 ? rgb(0, 0, 40) : want == 2 ? rgb(40, 0, 0) : 0);
}

void runAlert() {
  uint32_t t = millis() - modeSince;
  bool esc = t > 30000;
  int head = (t / (esc ? 40 : 70)) % RING_LEDS;
  ring.clear();
  for (int i = 0; i < 5; i++) ring.setPixelColor((head - i + RING_LEDS) % RING_LEDS, rgb(0, (esc ? 255 : 160) >> i, 0));
  ring.show();
  uint32_t c = t % (esc ? 1000 : 2000);
  bool beep = (c < 120) || (c >= 200 && c < 320) || (c >= 400 && c < 520);
  buzz(beep ? 2700 : 0);
  motor(c < (esc ? 800u : 400u));
}

void runAcked() {
  uint32_t t = millis() - modeSince;
  int lit = min((int)(t / 30), RING_LEDS);
  static uint32_t epoch = 0;
  static int last = -1;
  if (newEpoch(epoch)) last = -1;
  if (lit != last) {
    last = lit;
    ring.clear();
    for (int i = 0; i < lit; i++) ring.setPixelColor(i, rgb(0, 0, lit < RING_LEDS ? 200 : 30));
    ring.show();
  }
  buzz(t < 80 ? 2200 : (t < 160 ? 3200 : 0));                       // chirp
}

void runOutOfRange() {
  uint32_t t = millis() - modeSince;
  bool burst = t < OOR_FIRST_MS || ((t - OOR_FIRST_MS) % OOR_REPEAT_MS) < OOR_BURST_MS;
  if (burst) {
    // red strobe, two-tone siren, vibration pulses
    ringFill(((t / 120) % 2) ? rgb(255, 0, 0) : 0);
    if (!oorMuted) {
      buzz(((t / 250) % 2) ? 2400 : 3100);
      motor((t % 600) < 300);
    } else quiet();
  } else {
    // red double blink every 3 s
    uint32_t c = t % 3000;
    bool on = c < 120 || (c >= 250 && c < 370);
    ringFill(on ? rgb(160, 0, 0) : 0);
    quiet();
  }
}

void runBack() {                                                    // chirp-chirp + triple green flash
  uint32_t t = millis() - modeSince;
  bool chirp1 = t < 90, chirp2 = t >= 160 && t < 250;
  buzz(chirp1 || chirp2 ? 2000 + (t % 160) * 12 : 0);               // rising chirps
  ringFill((t < 900 && (t % 300) < 150) ? rgb(0, 200, 0) : 0);
  if (t > 1000) setMode(resumeMode);
}

void runTest() {                                                    // red, green, blue, chase, beeps, motor
  uint32_t t = millis() - modeSince;
  if (t < 3000) { const uint32_t c[] = {rgb(255, 0, 0), rgb(0, 255, 0), rgb(0, 0, 255)}; ringFill(c[t / 1000]); }
  else if (t < 3000 + RING_LEDS * 100) { ring.clear(); ring.setPixelColor((t - 3000) / 100, rgb(0, 0, 255)); ring.show(); }
  else if (t < 6000) { ringFill(0); uint32_t b = t - (3000 + RING_LEDS * 100); buzz(b < 1350 && (b % 450) < 200 ? 2700 : 0); }
  else if (t < 7000) { buzz(0); motor(true); }
  else { motor(false); Serial.println("Self test done"); setMode(docked ? M_DOCKED : M_IDLE); }
}

extern bool otaRunning;
// First contact with the base after power-up: green flash x3 + chirp-chirp over whatever is showing, once
void connectFx() {
  if (!connectFxStart) return;
  uint32_t t = millis() - connectFxStart;
  if (t > 1000 || mode == M_OOR || mode == M_BACK || mode == M_ALERT || otaRunning) {
    connectFxStart = 0; buzz(0); modeSince = millis();             // modeSince: makes the mode redraw
    return;
  }
  bool chirp1 = t < 90, chirp2 = t >= 160 && t < 250;
  buzz(chirp1 || chirp2 ? 2000 + (t % 160) * 12 : 0);
  ringFill((t < 900 && (t % 300) < 150) ? rgb(0, 200, 0) : 0);
}

// ======================= Mode decisions =======================
// True while a computer's USB port is connected to the S3 module's own USB (native USB serial). The LOLIN32
// prototype's USB goes through a separate USB-serial chip, so it can't be detected this way.
bool usbHostConnected() {
#if !defined(BOARD_LOLIN) && defined(ARDUINO_USB_MODE) && ARDUINO_USB_MODE && ARDUINO_USB_CDC_ON_BOOT
  return HWCDC::isConnected();
#else
  return false;
#endif
}

void decideMode() {
  if (mode == M_TEST) return;
  static bool lastDock = docked;
  if (docked != lastDock) {
    lastDock = docked;
    Serial.printf("Dock: %s\n", docked ? "placed" : "lifted");
    if (docked) { setMode(M_DOCKED); return; }                         // docking ends a page / alarm
    setMode(M_IDLE);
  }
  if (docked) { if (mode != M_DOCKED) setMode(M_DOCKED); return; }

  bool up = linkUp();
  // Charging = never an out-of-range alarm. The dock is handled above; USB-C from a computer is caught
  // here (a plain USB charger can't be detected on these boards: no sense line on the USB 5 V).
  bool usb = usbHostConnected();
  if (mode == M_OOR && usb) { Serial.println("USB connected: out-of-range alarm off"); setMode(resumeMode); return; }
  if (mode != M_OOR && mode != M_BACK && everLinked && !up && !usb) {
    resumeMode = (mode == M_ALERT || mode == M_ACKED) ? mode : M_IDLE;
    Serial.println("Base lost: OUT OF RANGE");
    setMode(M_OOR);
    return;
  }
  if (mode == M_OOR && up && hbStreak >= 3) { setMode(M_BACK); return; }   // 3 heartbeats in a row
  if (mode == M_DOCKED) setMode(M_IDLE);
}

// ======================= Wi-Fi (updates, page later) =======================
// WIFI_ALWAYS 1 (default): the pager joins a Wi-Fi network from secrets.h whenever it can; 0: only
// while docked. Either way it then accepts ArduinoOTA uploads and reports its IP to the base.
// The base link comes first: ESP-NOW has to use the access point's channel while joined, so if no
// base heartbeat arrives on that channel within WIFI_NO_BASE_MS, Wi-Fi is dropped for
// WIFI_HOLD_MS so the pager can look for the base on the other channels. If the base turns out to
// be on a different channel from the network, Wi-Fi stays off for WIFI_MISMATCH_HOLD_MS.
#ifndef WIFI_ALWAYS
#define WIFI_ALWAYS 1
#endif
const uint32_t WIFI_NO_BASE_MS = 8000;
const uint32_t WIFI_HOLD_MS = 60000;
const uint32_t WIFI_MISMATCH_HOLD_MS = 600000;
#ifdef WIFI_NETWORKS
struct WifiCred { const char* ssid; const char* pass; };
const WifiCred WIFI_LIST[] = WIFI_NETWORKS;
const size_t WIFI_COUNT = sizeof(WIFI_LIST) / sizeof(WIFI_LIST[0]);
#else
const size_t WIFI_COUNT = 0;
#endif
enum UpdState { U_OFF, U_SCANNING, U_JOINING, U_ONLINE, U_HOLD };
UpdState upd = U_OFF;
size_t wifiIdx = 0;
uint32_t updAt = 0, holdUntil = 0;
bool otaStarted = false, otaRunning = false;
String hostName;
// Once per power-up, after first joining Wi-Fi: an open hotspot named after the pager number and IP
// (e.g. PoolQueue-Pager3-192-168-1-90) for 3 minutes, so the address can be read from a phone.
const uint32_t ANNOUNCE_MS = 180000;
uint32_t announceUntil = 0;
bool announced = false;
void stopAnnounce() {
  if (!announceUntil) return;
  announceUntil = 0;
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  Serial.println("IP hotspot off");
}
void startAnnounce() {
  if (announced) return;
  announced = true;
  String ip = WiFi.localIP().toString();
  ip.replace(".", "-");
  String ap = "PoolQueue-Pager" + String(pagerNumber) + "-" + ip;
  if (ap.length() > 32) ap = "PoolQueue-P" + String(pagerNumber) + "-" + ip;   // Wi-Fi names: 32 characters max
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(ap.c_str(), nullptr, WiFi.channel());     // open, on the network's channel; just a name
  announceUntil = millis() + ANNOUNCE_MS;
  Serial.printf("Showing the IP as Wi-Fi network \"%s\" for 3 minutes\n", ap.c_str());
}

bool wifiBusy() { return upd == U_SCANNING || upd == U_JOINING || upd == U_ONLINE; }

void otaSetup() {
  ArduinoOTA.setHostname(hostName.c_str());
  if (strlen(OTA_PASSWORD)) ArduinoOTA.setPassword(OTA_PASSWORD);
  ArduinoOTA.onStart([]() { otaRunning = true; quiet(); ringFill(0); Serial.println("Update: receiving"); });
  ArduinoOTA.onProgress([](unsigned int done, unsigned int total) {
    int lit = RING_LEDS * done / total;
    ring.clear();
    for (int i = 0; i < lit; i++) ring.setPixelColor(i, rgb(0, 0, 120));
    ring.show();
  });
  ArduinoOTA.onEnd([]() { Serial.println("Update: done, restarting"); });
  ArduinoOTA.onError([](ota_error_t e) { otaRunning = false; Serial.printf("Update: error %u\n", e); });
  ArduinoOTA.begin();
  otaStarted = true;
}

void wifiOff(uint32_t holdMs, const char* why) {
  stopAnnounce();                                       // the hotspot would pin the channel
  WiFi.disconnect(false, false);
  esp_wifi_set_ps(WIFI_PS_NONE);
  upd = holdMs ? U_HOLD : U_OFF;
  holdUntil = millis() + holdMs;
  lastHopMs = millis();
  Serial.printf("Wi-Fi off: %s\n", why);
}

void wifiLoop() {
  if (WIFI_COUNT == 0) return;                      // no networks in secrets.h: USB updates only
#ifdef WIFI_NETWORKS
  // Charging (dock, or a computer on the S3's USB) = Wi-Fi first: no alarm can go off, and that's when
  // updates happen. Off the dock the base link comes first.
  bool wifiFirst = docked || usbHostConnected();
  bool want = WIFI_ALWAYS || docked;
  if (!want) { if (upd != U_OFF && !otaRunning) wifiOff(0, "lifted (Wi-Fi only on the dock)"); return; }
  switch (upd) {
    case U_HOLD:
      if (wifiFirst && holdUntil > millis() + 10000) holdUntil = millis() + 10000;   // charging: retry soon
      if (millis() < holdUntil) break;
      upd = U_OFF;
      // fall through: try again
    case U_OFF: {
      // after power-up, give the base up to 20 s to be found first, so Wi-Fi can be joined on its channel
      if (!everLinked && !wifiFirst && millis() < 20000) break;
      // one network per attempt (rotating); off the dock and once the base's channel is known, only on
      // that channel, so joining never leaves a long gap in the heartbeats
      const WifiCred& n = WIFI_LIST[wifiIdx % WIFI_COUNT];
      if (everLinked && !wifiFirst) {
        // off the dock: look for the network on the base's channel ONLY (the radio never leaves it)
        WiFi.scanNetworks(true, false, false, 300, baseChannel);
        upd = U_SCANNING; updAt = millis();
        break;
      }
      Serial.printf("Joining Wi-Fi \"%s\"\n", n.ssid);
      WiFi.begin(n.ssid, n.pass);
      upd = U_JOINING; updAt = millis();
      break;
    }
    case U_SCANNING: {
      int found = WiFi.scanComplete();
      if (found == WIFI_SCAN_RUNNING && millis() - updAt < 3000) break;
      const WifiCred& n = WIFI_LIST[wifiIdx % WIFI_COUNT];
      int best = -1;
      for (int i = 0; i < found; i++)
        if (WiFi.SSID(i) == n.ssid && WiFi.channel(i) == baseChannel && (best < 0 || WiFi.RSSI(i) > WiFi.RSSI(best))) best = i;
      if (best < 0) {
        WiFi.scanDelete();
        wifiIdx++;
        Serial.printf("Wi-Fi \"%s\" isn't on the base's channel %d here\n", n.ssid, baseChannel);
        wifiOff(WIFI_MISMATCH_HOLD_MS, "no network on the base's channel (retry in 10 min, or at once on the dock)");
        setChannel(baseChannel);
        break;
      }
      uint8_t bssid[6];
      memcpy(bssid, WiFi.BSSID(best), 6);
      WiFi.scanDelete();
      Serial.printf("Joining Wi-Fi \"%s\" on the base's channel %d\n", n.ssid, baseChannel);
      WiFi.begin(n.ssid, n.pass, baseChannel, bssid);               // that access point, no scanning
      upd = U_JOINING; updAt = millis();
      break;
    }
    case U_JOINING:
      if (WiFi.status() == WL_CONNECTED) {
        uint8_t apCh = WiFi.channel();
        // base heard recently on another channel: this network can't be used with it
        if (!wifiFirst && everLinked && millis() - lastHeartbeatMs < 30000 && apCh != baseChannel) {
          Serial.printf("Network is on channel %d, base on %d\n", apCh, baseChannel);
          wifiOff(WIFI_MISMATCH_HOLD_MS, "network and base on different channels (retry in 10 min)");
          setChannel(baseChannel);
          break;
        }
        if (everLinked && apCh != baseChannel)
          Serial.printf("Charging: staying on Wi-Fi (channel %d) for updates; the base (channel %d) can't hear this pager until it's lifted\n", apCh, baseChannel);
        upd = U_ONLINE; updAt = millis();
        WiFi.setSleep(false);
        channel = apCh;
        Serial.printf("Wi-Fi: %s  IP %s  (%s.local)  channel %d\n", WiFi.SSID().c_str(),
                      WiFi.localIP().toString().c_str(), hostName.c_str(), channel);
        if (!otaStarted) otaSetup();
        startAnnounce();
        sendStatus();
      } else if (millis() - updAt > 8000) {          // not joined: next network on the next attempt
        wifiIdx++;
        wifiOff(WIFI_HOLD_MS, "network not joined (next try in 1 min)");
        setChannel(baseChannel);
      }
      break;
    case U_ONLINE: {
      if (WiFi.status() != WL_CONNECTED) { upd = U_JOINING; updAt = millis(); break; }
      uint32_t since = max(lastHeartbeatMs, updAt);
      if (!otaRunning && !wifiFirst && millis() - since > WIFI_NO_BASE_MS)
        wifiOff(WIFI_HOLD_MS, "no base on the network's channel: looking on the others for 1 min");
      break;
    }
  }
#endif
  if (otaStarted && upd == U_ONLINE) ArduinoOTA.handle();
  if (announceUntil && millis() > announceUntil) stopAnnounce();
}

// ======================= Serial =======================
void printInfo() {
  Serial.printf("Pager #%u  fw %d.%d  MAC %s\n", pagerNumber, FW_MAJOR, FW_MINOR, WiFi.macAddress().c_str());
  Serial.printf("Mode %s | battery %.2f V (%d%%) | %s | channel %d | base %s",
                MODE_NAMES[mode], vbatCache, batteryPercent(), docked ? "docked" : "off the dock", channel,
                linkUp() ? "in range" : (everLinked ? "LOST" : "not found yet"));
  if (everLinked) Serial.printf(" (last heartbeat %lu ms ago, %d dBm)", (unsigned long)(millis() - lastHeartbeatMs), lastHbRssi);
  Serial.println();
  if (WIFI_COUNT == 0) Serial.println("Wi-Fi / updates: USB only (no WIFI_NETWORKS in secrets.h)");
  else if (upd == U_ONLINE) Serial.printf("Wi-Fi / updates: ready at %s (%s.local)\n", WiFi.localIP().toString().c_str(), hostName.c_str());
  else if (upd == U_HOLD) Serial.printf("Wi-Fi: off for %lu s more (base link first)\n", (unsigned long)((holdUntil - millis()) / 1000));
  else Serial.println(upd == U_JOINING ? "Wi-Fi: joining..." : (WIFI_ALWAYS ? "Wi-Fi: off" : "Wi-Fi: dock the pager to enable updates"));
}
void help() {
  Serial.println("Commands: n<1-15> set number (e.g. n3), i info, t self test, a fake page, o fake out of range, h help");
}
void serialLoop() {
  static String line;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r') continue;
    if (c != '\n') { line += c; if (line.length() < 8) continue; }
    line.trim();
    if (line.length() == 0) { line = ""; continue; }
    char k = line[0];
    if (k == 'n') {
      int n = line.substring(1).toInt();
      if (n >= 1 && n <= 15) setNumber(n);
      else Serial.println("Use n1 .. n15");
    } else if (k == 'i') printInfo();
    else if (k == 't') { setMode(M_TEST); }
    else if (k == 'a') { currentPage = 0xFFFF; setMode(M_ALERT); }
    else if (k == 'o') { if (!everLinked) everLinked = true; lastHeartbeatMs = millis() - LINK_LOST_MS - 1; }
    else if (k == 'h') help();
    line = "";
  }
}

// ======================= Setup / loop =======================
void setup() {
#if BUZZER_ACTIVE
  pinMode(PIN_BUZZER, OUTPUT); digitalWrite(PIN_BUZZER, LOW);       // outputs safe first
#else
  ledcAttach(PIN_BUZZER, 2700, 8); ledcWrite(PIN_BUZZER, 0);       // outputs safe first
#endif
#ifdef PIN_BOARD_LED
  pinMode(PIN_BOARD_LED, OUTPUT); digitalWrite(PIN_BOARD_LED, HIGH);
#endif
  ledcAttach(PIN_MOTOR, 20000, 8); ledcWrite(PIN_MOTOR, 0);
  pinMode(PIN_TOUCH, TOUCH_ACTIVE_HIGH ? INPUT_PULLDOWN : INPUT_PULLUP);
  analogSetPinAttenuation(PIN_BATT_ADC, ADC_11db);
  analogSetPinAttenuation(PIN_DOCK_ADC, ADC_11db);
  ring.begin(); ring.setBrightness(MAX_BRIGHTNESS); ringFill(0);

  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 1500) delay(10);

  prefs.begin("pager", false);
  pagerNumber = prefs.getUChar("num", 0);
  bootId = esp_random();
  vbatCache = battVolts();
  docked = onDockRaw();

  radioBegin();
  hostName = pagerNumber ? "poolqueue-pager-" + String(pagerNumber) : "poolqueue-pager-" + WiFi.macAddress().substring(12, 14) + WiFi.macAddress().substring(15, 17);
  hostName.toLowerCase();
  Serial.printf("\nPoolQueue Pager (%s) fw %d.%d, pager #%u, MAC %s\n", BOARD_NAME, FW_MAJOR, FW_MINOR, pagerNumber, WiFi.macAddress().c_str());
  if (pagerNumber == 0) Serial.println("Pager number not set: type n1 .. n15");
  help();
  mode = docked ? M_DOCKED : M_IDLE; modeSince = millis();
}

void loop() {
  sampleInputs();
  handleRx();
  channelHunt();
  touchLoop();
  serialLoop();
  wifiLoop();
  if (otaRunning) { delay(1); return; }               // an upload is in progress: nothing else
  decideMode();
  switch (mode) {
    case M_DOCKED: runDocked(); break;
    case M_IDLE:   runIdle(); break;
    case M_ALERT:  runAlert(); break;
    case M_ACKED:  runAcked(); break;
    case M_OOR:    runOutOfRange(); break;
    case M_BACK:   runBack(); break;
    case M_TEST:   runTest(); break;
  }
  connectFx();
  statusLoop();
  delay(5);
}
