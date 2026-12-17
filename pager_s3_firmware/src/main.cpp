// Pool pager firmware for the ESP32-S3 pager board (pcb/pager_main), first field-test version.
//
// Radio: ESP-NOW only (no office Wi-Fi on the pager). The base broadcasts a heartbeat every second;
// the pager finds the base's channel by itself (scans channels 1-13) and reports its status.
// Messages: shared/pager_link.h. Hardware: docs/esp32s3_pager_hardware.md.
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
#include <Adafruit_NeoPixel.h>
#include "pager_link.h"

#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef PAGER_LINK_KEY
#warning "No include/secrets.h with PAGER_LINK_KEY: using the built-in test key (must match the base)"
#define PAGER_LINK_KEY "pool-pager-test-key-change-me"
#endif

#define FW_MAJOR 0
#define FW_MINOR 2

// ---- Pins (pcb/pager_main/design_main.py) ----
#define PIN_DOCK_ADC   1
#define PIN_BATT_ADC   2
#define PIN_TOUCH      4
#define TOUCH_ACTIVE_HIGH 1          // not yet checked with the real touch module
#define PIN_RING       5
#define PIN_BUZZER    12
#define PIN_MOTOR     13

// ---- Tuning ----
#define RING_LEDS        16
#define MAX_BRIGHTNESS   64          // global cap (battery, LED current)
#define DIVIDER_RATIO    2.0f
#define DOCKED_VOLTS     3.0f        // dock input (after the /2 divider, scaled back) above this = docked
#define MOTOR_DUTY       255         // 3 V motor on the 3.3 V rail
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
void buzz(uint32_t freq) {              // 0 = silent. Passive buzzer: PWM only, never DC.
  if (freq == buzzFreq) return;
  buzzFreq = freq;
  if (freq) { ledcChangeFrequency(PIN_BUZZER, freq, 8); ledcWrite(PIN_BUZZER, 128); }
  else ledcWrite(PIN_BUZZER, 0);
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
uint8_t channel = 1;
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
  channel = prefs.getUChar("ch", 1);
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

// Not hearing the base: step through the channels (stays put while heartbeats arrive)
void channelHunt() {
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
  plink::seal(m, PAGER_LINK_KEY);
  esp_now_send(BROADCAST, (const uint8_t*)&m, sizeof(m));
}

void statusLoop() {
  static uint32_t last = 0, lastBurst = 0;
  if (millis() < burstUntil && millis() - lastBurst > 150) { lastBurst = millis(); sendStatus(); return; }
  if (millis() - last >= STATUS_EVERY_MS) { last = millis(); sendStatus(); }
}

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
      lastHeartbeatMs = millis();
      lastHbRssi = it.rssi;
      if (!everLinked) Serial.printf("Base found on channel %d (%d dBm)\n", channel, it.rssi);
      everLinked = true;
      if (prefs.getUChar("ch", 0) != channel) prefs.putUChar("ch", channel);
      if (!wasUp) sendStatus();
      continue;
    }
    if (memcmp(m.target, myMac, 6) != 0) continue;                 // for another pager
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

// ======================= Mode decisions =======================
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
  if (mode != M_OOR && mode != M_BACK && everLinked && !up) {
    resumeMode = (mode == M_ALERT || mode == M_ACKED) ? mode : M_IDLE;
    Serial.println("Base lost: OUT OF RANGE");
    setMode(M_OOR);
    return;
  }
  if (mode == M_OOR && up) { setMode(M_BACK); return; }
  if (mode == M_DOCKED) setMode(M_IDLE);
}

// ======================= Serial =======================
void printInfo() {
  Serial.printf("Pager #%u  fw %d.%d  MAC %s\n", pagerNumber, FW_MAJOR, FW_MINOR, WiFi.macAddress().c_str());
  Serial.printf("Mode %s | battery %.2f V (%d%%) | %s | channel %d | base %s",
                MODE_NAMES[mode], vbatCache, batteryPercent(), docked ? "docked" : "off the dock", channel,
                linkUp() ? "in range" : (everLinked ? "LOST" : "not found yet"));
  if (everLinked) Serial.printf(" (last heartbeat %lu ms ago, %d dBm)", (unsigned long)(millis() - lastHeartbeatMs), lastHbRssi);
  Serial.println();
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
      if (n >= 1 && n <= 15) { pagerNumber = n; prefs.putUChar("num", n); Serial.printf("Pager number set to %d\n", n); sendStatus(); }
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
  ledcAttach(PIN_BUZZER, 2700, 8); ledcWrite(PIN_BUZZER, 0);       // outputs safe first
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
  Serial.printf("\nPool pager (S3) fw %d.%d, pager #%u, MAC %s\n", FW_MAJOR, FW_MINOR, pagerNumber, WiFi.macAddress().c_str());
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
  statusLoop();
  delay(5);
}
