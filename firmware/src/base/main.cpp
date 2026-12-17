// PoolQueue BASE firmware - step 2: network + pager radio (field-test version)
//
// Wi-Fi: rejoins the network it was set up on (or one listed in secrets.h). If none can be joined it
// opens the open setup hotspot "PoolQueue-Base" (SETUP_AP_SSID): join it from a phone, pick the network
// and enter its password; the base saves it and connects. Serves the pager page at http://<ip>/ (and
// http://<BASE_HOSTNAME>.local where the network allows mDNS).
//
// Pager radio (ESP-NOW, messages in firmware/include/pager_link.h): a heartbeat every second on the base's
// Wi-Fi channel, so pagers know they're in range; a list of the pagers it hears; Page / Cancel per
// pager. A page is repeated until the pager reports it (or PAGE_GIVE_UP_MS passes).
// Queue, badge reader and pager binding come later.
//
// STATUS: compiles (C3 SuperMini and LOLIN32 Lite); not yet tested with pagers.

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <WiFiManager.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_random.h>
#include "pager_link.h"

// Settings for the whole system: firmware/include/secrets.h (copy firmware/include/secrets.example.h)
#if __has_include("secrets.h")
#include "secrets.h"                                    // optional: everything has a default
#endif
#ifndef PAGER_LINK_KEY
#define PAGER_LINK_KEY "poolqueue-test-key-change-me"
#endif

#ifndef SETUP_AP_SSID
#define SETUP_AP_SSID "PoolQueue-Base"
#endif
#ifndef BASE_HOSTNAME
#define BASE_HOSTNAME "poolqueue-base"
#endif
#ifndef ADMIN_PASSWORD
#define ADMIN_PASSWORD ""
#endif
struct WifiCred { const char *ssid; const char *pass; };
#ifdef WIFI_NETWORKS
static const WifiCred WIFI_LIST[] = WIFI_NETWORKS;
static const size_t WIFI_COUNT = sizeof(WIFI_LIST) / sizeof(WIFI_LIST[0]);
#else
static const WifiCred WIFI_LIST[] = {{"", ""}};
static const size_t WIFI_COUNT = 0;
#endif

static WebServer server(80);

// ======================= Wi-Fi =======================
static bool waitConnected(uint32_t ms) {
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < ms) delay(250);
  if (WiFi.status() != WL_CONNECTED) return false;
  Serial.printf("Connected to \"%s\": IP %s, channel %d\n", WiFi.SSID().c_str(), WiFi.localIP().toString().c_str(), WiFi.channel());
  return true;
}

// 1) the network saved through the setup hotspot (or last joined), 2) networks listed in secrets.h,
// strongest first
static bool connectWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(BASE_HOSTNAME);
  WiFiManager wm;
  if (wm.getWiFiIsSaved()) {
    Serial.printf("Joining saved network \"%s\"...\n", wm.getWiFiSSID(true).c_str());
    WiFi.begin();
    if (waitConnected(15000)) return true;
    Serial.println("  failed");
  }
  if (WIFI_COUNT == 0) return false;
  int found = WiFi.scanNetworks();
  Serial.printf("Wi-Fi scan: %d networks\n", found);

  struct Candidate { size_t idx; int rssi; };
  Candidate cand[WIFI_COUNT];
  size_t n = 0;
  for (size_t i = 0; i < WIFI_COUNT; i++) {
    int best = -1000;
    for (int j = 0; j < found; j++)
      if (WiFi.SSID(j) == WIFI_LIST[i].ssid && WiFi.RSSI(j) > best) best = WiFi.RSSI(j);
    if (best > -1000) cand[n++] = {i, best};
  }
  WiFi.scanDelete();
  for (size_t a = 0; a < n; a++)                       // strongest first
    for (size_t b = a + 1; b < n; b++)
      if (cand[b].rssi > cand[a].rssi) { Candidate t = cand[a]; cand[a] = cand[b]; cand[b] = t; }

  for (size_t k = 0; k < n; k++) {
    const WifiCred &c = WIFI_LIST[cand[k].idx];
    Serial.printf("Joining \"%s\" (RSSI %d)...\n", c.ssid, cand[k].rssi);
    WiFi.begin(c.ssid, c.pass);
    if (waitConnected(15000)) return true;
    Serial.println("  failed");
    WiFi.disconnect(false);
  }
  return false;
}

// Open setup hotspot for up to 5 minutes: join it from a phone, pick the network, enter its password.
// The base saves the network and connects. Returns true when connected.
static bool runSetupHotspot() {
  Serial.printf("No network joined: open setup hotspot \"%s\" for 5 minutes. Join it from a phone and pick the network.\n", SETUP_AP_SSID);
  WiFiManager wm;
  wm.setConfigPortalTimeout(300);
  wm.setTitle("PoolQueue Base");
  bool ok = wm.startConfigPortal(SETUP_AP_SSID);        // open hotspot: no password needed to set it up
  if (ok) waitConnected(5000);
  return ok && WiFi.status() == WL_CONNECTED;
}

// Keep trying until the base is on a network (setup hotspot in between)
static void joinNetwork() {
  while (!connectWifi()) {
    if (runSetupHotspot()) break;
  }
  WiFi.setAutoReconnect(true);
}

static uint8_t currentChannel() {
  uint8_t ch = 1; wifi_second_chan_t sc;
  esp_wifi_get_channel(&ch, &sc);
  return ch;
}

// ======================= IP announcement =======================
// Once per power-up, after joining Wi-Fi: an open hotspot named after the IP (e.g.
// PoolQueue-Base-192-168-1-87) for 3 minutes, so the address can be read from any phone's Wi-Fi list.
static const uint32_t ANNOUNCE_MS = 180000;
static uint32_t announceUntil = 0;
static bool announced = false;
static void radioBegin();

static void announceIp() {
  if (announced || WiFi.status() != WL_CONNECTED) return;
  announced = true;
  String ip = WiFi.localIP().toString();
  ip.replace(".", "-");
  String ap = "PoolQueue-Base-" + ip;
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(ap.c_str(), nullptr, WiFi.channel());     // open, on the network's channel; just a name
  announceUntil = millis() + ANNOUNCE_MS;
  Serial.printf("Showing the IP as Wi-Fi network \"%s\" for 3 minutes\n", ap.c_str());
}
static void announceLoop() {
  if (!announceUntil || millis() < announceUntil) return;
  announceUntil = 0;
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  radioBegin();                                         // re-attach ESP-NOW after the mode change
  Serial.println("IP hotspot off");
}

// ======================= Pager radio =======================
static const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static const uint32_t HEARTBEAT_MS = 1000;
static const uint32_t PAGE_REPEAT_MS = 400;
static const uint32_t PAGE_GIVE_UP_MS = 120000;
static const uint32_t CANCEL_FOR_MS = 3000;
static const uint32_t PAGER_STALE_MS = 15000;          // matches the pager's out-of-range threshold

struct RxItem { plink::Msg m; uint8_t src[6]; int8_t rssi; };
static QueueHandle_t rxQueue;
static uint32_t bootId, txSeq = 0;
static uint16_t nextPageId;
static plink::ReplayFilter<24> replay;

struct Pager {
  bool used = false;
  uint8_t mac[6];
  uint8_t number = 0, state = 0, fwMajor = 0, fwMinor = 0;
  bool docked = false;
  uint16_t battMv = 0, reportedPage = 0;
  int8_t rssiAtPager = 0, rssiAtBase = 0;
  uint32_t lastSeen = 0;
  uint32_t ip = 0;                                     // pager's IP while it's on Wi-Fi (updates)
  // paging
  uint16_t pageId = 0;
  bool paging = false, delivered = false, acked = false, gaveUp = false;
  uint32_t pageStart = 0, lastSend = 0, cancelUntil = 0, lastCancelSend = 0;
  // number assignment
  uint8_t wantNumber = 0;
  uint32_t numberUntil = 0, lastNumberSend = 0;
};
static const int MAX_PAGERS = 20;                      // ESP-NOW directly addressed device limit (design.md)
static Pager pagers[MAX_PAGERS];

static Pager* findPager(const uint8_t mac[6], bool create) {
  for (auto& p : pagers) if (p.used && memcmp(p.mac, mac, 6) == 0) return &p;
  if (!create) return nullptr;
  for (auto& p : pagers) if (!p.used) { p = Pager(); p.used = true; memcpy(p.mac, mac, 6); return &p; }
  return nullptr;
}

static void onRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (len != sizeof(plink::Msg)) return;
  RxItem it;
  memcpy(&it.m, data, sizeof(plink::Msg));
  memcpy(it.src, info->src_addr, 6);
  it.rssi = info->rx_ctrl ? info->rx_ctrl->rssi : 0;
  xQueueSend(rxQueue, &it, 0);
}

static void radioBegin() {
  esp_now_deinit();
  WiFi.setSleep(false);                                // the base listens all the time
  if (esp_now_init() != ESP_OK) { Serial.println("ESP-NOW init failed"); return; }
  esp_now_register_recv_cb(onRecv);
  esp_now_peer_info_t p = {};
  memcpy(p.peer_addr, BROADCAST, 6);
  p.channel = 0;                                       // the current channel
  p.ifidx = WIFI_IF_STA;
  esp_now_add_peer(&p);
  Serial.printf("Pager radio on channel %d\n", currentChannel());
}

static void sendMsg(uint8_t type, const uint8_t* target, uint16_t pageId, uint8_t number = 0) {
  plink::Msg m = {};
  m.magic = plink::MAGIC; m.type = type;
  if (target) memcpy(m.target, target, 6);
  m.boot = bootId; m.seq = ++txSeq; m.pageId = pageId; m.number = number;
  m.channel = currentChannel();
  plink::seal(m, PAGER_LINK_KEY);
  esp_now_send(BROADCAST, (const uint8_t*)&m, sizeof(m));
}

static void handleRx() {
  RxItem it;
  while (xQueueReceive(rxQueue, &it, 0) == pdTRUE) {
    plink::Msg& m = it.m;
    if (!plink::verify(m, PAGER_LINK_KEY) || m.type != plink::STATUS) continue;
    if (!replay.fresh(it.src, m.boot, m.seq)) continue;
    Pager* p = findPager(it.src, true);
    if (!p) continue;
    bool isNew = p->lastSeen == 0;
    p->number = m.number; p->state = m.state; p->docked = m.docked; p->battMv = m.battMv;
    p->rssiAtPager = m.rssi; p->rssiAtBase = it.rssi; p->reportedPage = m.pageId;
    p->fwMajor = m.fwMajor; p->fwMinor = m.fwMinor; p->lastSeen = millis(); p->ip = m.ip;
    if (isNew) Serial.printf("Pager %s (#%u) found, %d dBm\n", plink::macStr(p->mac).c_str(), p->number, it.rssi);
    if (p->paging && m.pageId == p->pageId) {
      if (m.state == plink::ST_ALERT || m.state == plink::ST_ACKED) p->delivered = true;
      if (m.state == plink::ST_ACKED) p->acked = true;
      if (p->delivered && (m.state == plink::ST_DOCKED || m.state == plink::ST_IDLE)) p->paging = false;   // docked / done
    }
  }
}

static void radioLoop() {
  static uint32_t lastHb = 0;
  uint32_t now = millis();
  if (now - lastHb >= HEARTBEAT_MS) { lastHb = now; sendMsg(plink::HEARTBEAT, nullptr, 0); }
  for (auto& p : pagers) {
    if (!p.used) continue;
    if (p.paging && !p.delivered && now - p.lastSend >= PAGE_REPEAT_MS) {
      if (now - p.pageStart > PAGE_GIVE_UP_MS) { p.paging = false; p.gaveUp = true; Serial.printf("Page to #%u not delivered\n", p.number); }
      else { p.lastSend = now; sendMsg(plink::PAGE, p.mac, p.pageId); }
    }
    if (p.wantNumber) {
      if (p.number == p.wantNumber) { Serial.printf("Pager %s is now #%u\n", plink::macStr(p.mac).c_str(), p.number); p.wantNumber = 0; }
      else if (now > p.numberUntil) { Serial.printf("Pager %s didn't take number %u\n", plink::macStr(p.mac).c_str(), p.wantNumber); p.wantNumber = 0; }
      else if (now - p.lastNumberSend >= 400) { p.lastNumberSend = now; sendMsg(plink::SET_NUMBER, p.mac, 0, p.wantNumber); }
    }
    if (p.cancelUntil && now < p.cancelUntil && now - p.lastCancelSend >= 300) { p.lastCancelSend = now; sendMsg(plink::CANCEL, p.mac, p.pageId); }
    else if (p.cancelUntil && now >= p.cancelUntil) p.cancelUntil = 0;
  }
}

static void startPage(Pager& p) {
  p.pageId = nextPageId++; if (nextPageId == 0) nextPageId = 1;
  p.paging = true; p.delivered = p.acked = p.gaveUp = false;
  p.pageStart = millis(); p.lastSend = 0; p.cancelUntil = 0;
  Serial.printf("Paging #%u (page %u)\n", p.number, p.pageId);
}
static void cancelPage(Pager& p) {
  p.paging = false;
  p.cancelUntil = millis() + CANCEL_FOR_MS; p.lastCancelSend = 0;
  Serial.printf("Cancel page to #%u\n", p.number);
}

// ======================= Web page =======================
// Everyone uses the page (queue, registering, paging the next players): no login.
// Only true admin functions (settings, page all / mute all, firmware upload; not built yet) call this.
#ifndef ADMIN_USER
#define ADMIN_USER "admin"
#endif
static bool adminAuthed() {
  if (strlen(ADMIN_PASSWORD) == 0) return true;
  if (server.authenticate(ADMIN_USER, ADMIN_PASSWORD)) return true;
  server.requestAuthentication();
  return false;
}

static const char PAGE_HTML[] PROGMEM = R"HTML(<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1"><title>PoolQueue Base</title>
<style>
:root{--bg:#f4f5f7;--card:#fff;--ink:#1d2330;--muted:#6b7280;--line:#e3e6ea;--acc:#1f6feb;--ok:#1a7f37;--bad:#cf222e}
@media (prefers-color-scheme:dark){:root{--bg:#0f1115;--card:#181b21;--ink:#e6e8eb;--muted:#9aa3ad;--line:#2a2f37;--acc:#4c8dff;--ok:#3fb950;--bad:#f85149}}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--ink);font:15px/1.4 system-ui,sans-serif}
main{max-width:900px;margin:0 auto;padding:16px}h1{font-size:20px;margin:4px 0 4px}
.muted{color:var(--muted);font-size:13px}.card{background:var(--card);border:1px solid var(--line);border-radius:10px;padding:12px;margin:12px 0;overflow-x:auto}
table{border-collapse:collapse;width:100%}th,td{text-align:left;padding:7px 8px;border-bottom:1px solid var(--line);white-space:nowrap}
th{color:var(--muted);font-weight:600;font-size:13px}button{border:1px solid var(--line);background:var(--bg);color:var(--ink);border-radius:8px;padding:6px 12px;font:inherit;cursor:pointer}
button:hover{border-color:var(--acc)}.ok{color:var(--ok)}.bad{color:var(--bad);font-weight:600}
</style></head><body><main>
<h1>PoolQueue Base</h1><div class="muted" id="net">-</div>
<div class="card"><table><thead><tr><th>Pager</th><th>State</th><th>Page</th><th>Signal (base / pager)</th><th>Battery</th><th>Last heard</th><th></th></tr></thead>
<tbody id="rows"><tr><td colspan="7" class="muted">No pagers heard yet</td></tr></tbody></table></div>
<div class="muted">Pagers appear here as soon as the base hears them. "Page" repeats until the pager confirms it got it.</div>
<script>
async function act(a,mac){await fetch('/api/'+a+'?mac='+mac,{method:'POST'});load()}
async function num(mac,cur){const n=prompt('Pager number (1-15)',cur||'');if(!n)return;
 const r=await fetch('/api/number?mac='+mac+'&n='+encodeURIComponent(n),{method:'POST'});if(!r.ok)alert(await r.text());load()}
async function load(){
 try{const r=await fetch('/api/pagers');const j=await r.json();
 document.getElementById('net').textContent=j.net+' · channel '+j.ch+' · up '+j.up+' s';
 const rows=j.pagers.map(p=>{const stale=p.ago>15;
  const st=stale?'<span class="bad">not heard</span>':(p.state=='out of range'?'<span class="bad">out of range</span>':p.state+(p.docked?' (docked)':''));
  return '<tr><td><b>'+(p.num?('#'+p.num):'(no number)')+'</b> <span class="muted">'+p.mac.slice(-5)+' fw '+p.fw+(p.ip?' · '+p.ip:'')+'</span></td><td>'+st+'</td><td>'+p.page+'</td>'+
  '<td>'+p.rb+' / '+p.rp+' dBm</td><td>'+(p.mv/1000).toFixed(2)+' V</td><td>'+p.ago+' s</td>'+
  '<td><button onclick="act(\'page\',\''+p.mac+'\')">Page</button> <button onclick="act(\'cancel\',\''+p.mac+'\')">Cancel</button> '+
  '<button onclick="num(\''+p.mac+'\','+p.num+')">'+(p.setting?'Setting #'+p.setting+'...':'Number')+'</button></td></tr>'}).join('');
 document.getElementById('rows').innerHTML=rows||'<tr><td colspan="7" class="muted">No pagers heard yet</td></tr>';
 }catch(e){}
}
load();setInterval(load,1000);
</script></main></body></html>)HTML";

static Pager* pagerFromArg() {
  String s = server.arg("mac");
  uint8_t mac[6];
  if (sscanf(s.c_str(), "%hhx:%hhx:%hhx:%hhx:%hhx:%hhx", &mac[0], &mac[1], &mac[2], &mac[3], &mac[4], &mac[5]) != 6) return nullptr;
  return findPager(mac, false);
}

static void handleRoot() { server.send_P(200, "text/html", PAGE_HTML); }

static void handlePagers() {
  String net = WiFi.SSID() + " · " + WiFi.localIP().toString() + " · " + String(WiFi.RSSI()) + " dBm";
  String j = "{\"net\":\"" + net + "\",\"ch\":" + String(currentChannel()) + ",\"up\":" + String(millis() / 1000) + ",\"pagers\":[";
  bool first = true;
  // sorted by pager number (unnumbered last)
  for (int num = 1; num <= 16; num++) {
    for (auto& p : pagers) {
      if (!p.used || (num <= 15 ? p.number != num : p.number != 0)) continue;
      String page = p.paging ? (p.acked ? "acknowledged" : p.delivered ? "delivered" : "sending...")
                             : (p.gaveUp ? "NOT delivered" : (p.acked ? "acknowledged" : "-"));
      if (!first) j += ",";
      first = false;
      j += "{\"mac\":\"" + plink::macStr(p.mac) + "\",\"num\":" + String(p.number) + ",\"state\":\"" + plink::stateName(p.state) +
           "\",\"docked\":" + String(p.docked ? "true" : "false") + ",\"page\":\"" + page + "\",\"rb\":" + String(p.rssiAtBase) +
           ",\"rp\":" + String(p.rssiAtPager) + ",\"mv\":" + String(p.battMv) + ",\"ago\":" + String((millis() - p.lastSeen) / 1000) +
           ",\"fw\":\"" + String(p.fwMajor) + "." + String(p.fwMinor) +
           "\",\"ip\":\"" + (p.ip ? IPAddress(p.ip).toString() : String("")) +
           "\",\"setting\":" + String(p.wantNumber) + "}";
    }
  }
  j += "]}";
  server.send(200, "application/json", j);
}

static void handlePage() {
  Pager* p = pagerFromArg();
  if (!p) { server.send(404, "text/plain", "Unknown pager"); return; }
  startPage(*p);
  server.send(200, "text/plain", "Paging");
}
// Give a pager its number (1-15). Setup, so admin-only (no login while ADMIN_PASSWORD is empty).
static void handleNumber() {
  if (!adminAuthed()) return;
  Pager* p = pagerFromArg();
  if (!p) { server.send(404, "text/plain", "Unknown pager"); return; }
  int n = server.arg("n").toInt();
  if (n < 1 || n > 15) { server.send(400, "text/plain", "Use a number from 1 to 15"); return; }
  for (auto& o : pagers)
    if (o.used && &o != p && o.number == n && millis() - o.lastSeen < 600000) {
      server.send(409, "text/plain", "Number " + String(n) + " is already used by pager " + plink::macStr(o.mac));
      return;
    }
  p->wantNumber = n; p->numberUntil = millis() + 30000; p->lastNumberSend = 0;
  Serial.printf("Setting pager %s to #%d\n", plink::macStr(p->mac).c_str(), n);
  server.send(200, "text/plain", "Setting number");
}
static void handleCancel() {
  Pager* p = pagerFromArg();
  if (!p) { server.send(404, "text/plain", "Unknown pager"); return; }
  cancelPage(*p);
  server.send(200, "text/plain", "Cancelled");
}

// ======================= Setup / loop =======================
void setup() {
  Serial.begin(115200);
  uint32_t t = millis();
  while (!Serial && millis() - t < 3000) delay(10);   // native-USB boards
  Serial.println("\nPoolQueue Base");
  bootId = esp_random();
  nextPageId = (esp_random() & 0x7FFF) | 1;            // pagers ignore a page id they already have
  rxQueue = xQueueCreate(32, sizeof(RxItem));

  joinNetwork();
  announceIp();
  radioBegin();

  if (MDNS.begin(BASE_HOSTNAME)) {
    MDNS.addService("http", "tcp", 80);
    Serial.printf("mDNS: http://%s.local (may not work on office networks)\n", BASE_HOSTNAME);
  }
  server.on("/", handleRoot);
  server.on("/api/pagers", handlePagers);
  server.on("/api/page", HTTP_POST, handlePage);
  server.on("/api/cancel", HTTP_POST, handleCancel);
  server.on("/api/number", HTTP_POST, handleNumber);
  server.begin();
}

void loop() {
  server.handleClient();
  announceLoop();
  handleRx();
  radioLoop();

  // If the office Wi-Fi stays down, rejoin (this blocks for a while: pagers may briefly lose the base)
  static uint32_t lastCheck = 0, downSince = 0;
  static uint8_t lastCh = 0;
  if (millis() - lastCheck > 5000) {
    lastCheck = millis();
    if (WiFi.status() != WL_CONNECTED) {
      if (!downSince) downSince = millis();
      if (millis() - downSince > 60000) {
        Serial.println("Wi-Fi lost for a minute, reconnecting...");
        server.stop();                                  // the setup hotspot uses port 80 itself
        joinNetwork();
        server.begin();
        radioBegin();
        downSince = 0;
      }
    } else downSince = 0;
    uint8_t ch = currentChannel();
    if (lastCh && ch != lastCh) Serial.printf("Wi-Fi channel changed %d -> %d (pagers will find it)\n", lastCh, ch);
    lastCh = ch;
  }
}
