// Hive Hub: any XIAO ESP32 (C3, C6, S3...) plugged into a USB charger in the house.
//
// It joins the house WiFi, listens for the hive node's ESP-NOW messages, answers each one
// (so the node knows it arrived, which channel to use, and how often to measure), and posts
// the readings on (ThingSpeak by default, at most one update every 16 seconds as its free plan allows).
// Readings the node saved up while the hub was away are posted with the time they were
// measured, so the charts have no gaps.
//
// ESP-NOW and WiFi share one radio, so the hub listens on whatever channel the router uses.
// The node finds that channel by itself. Nothing to set.
//
// Where readings go is kept in one small file, so it can change without touching the rest:
//   backend_thingspeak.h  (default) ThingSpeak, one channel per hive; field list in that file
//   backend_http_json.h   POST JSON to your own server, e.g. a Raspberry Pi
// Choose in config.h.
//
// Board: your XIAO from the esp32 board package (Espressif) 3.x.
// Libraries: OneWire and DallasTemperature (for the outdoor probe; set USE_OUTDOOR_PROBE 0 to skip).

#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_now.h>
#include <time.h>
#include "config.h"
#if USE_OUTDOOR_PROBE
#include <OneWire.h>
#include <DallasTemperature.h>
#endif
#include "hive_protocol.h"
#if defined(BACKEND_HTTP_JSON)
#include "backend_http_json.h"
#else
#include "backend_thingspeak.h"
#endif

#define NHIVES (sizeof(HIVES) / sizeof(HIVES[0]))

struct Pending { HiveReading r; uint32_t gotMs; int8_t rssi; };
Pending q[QUEUE_MAX];
volatile int qHead = 0, qLen = 0;
portMUX_TYPE qLock = portMUX_INITIALIZER_UNLOCKED;

uint16_t recent[8][8];   // last few sequence numbers per hive, to drop repeats
uint8_t  recentAt[8];
uint32_t lastPost = 0;

const HiveCfg *hiveCfg(uint8_t n) { for (size_t i = 0; i < NHIVES; i++) if (HIVES[i].number == n) return &HIVES[i]; return nullptr; }

uint8_t wifiChannel() { uint8_t ch; wifi_second_chan_t s; esp_wifi_get_channel(&ch, &s); return ch; }

// ---------- ESP-NOW: runs inside the WiFi task, so keep it short ----------
void onRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {   // esp32 core 3.x
  const uint8_t *mac = info->src_addr; int8_t rssi = info->rx_ctrl ? info->rx_ctrl->rssi : 0;
  if (len != sizeof(HiveReading)) return;
  HiveReading r; memcpy(&r, data, sizeof r);
  if (r.magic != HIVE_MAGIC || r.proto != HIVE_PROTO || r.type != MSG_READING || r.netId != NET_ID) return;
  if (!hiveCfg(r.hive) || r.hive < 1 || r.hive > 8) return;   // not one of ours: don't answer, the node keeps it

  // Answer straight away: the node only listens for a moment.
  if (!esp_now_is_peer_exist(mac)) {
    esp_now_peer_info_t p = {}; memcpy(p.peer_addr, mac, 6); p.channel = 0; p.ifidx = WIFI_IF_STA; p.encrypt = false;
    esp_now_add_peer(&p);
  }
  HiveAck a = {};
  a.magic = HIVE_MAGIC; a.proto = HIVE_PROTO; a.type = MSG_ACK; a.hive = r.hive; a.channel = wifiChannel();
  a.netId = NET_ID; a.seq = r.seq; a.tempMin = TEMP_MINUTES; a.weightMin = WEIGHT_MINUTES;
  esp_now_send(mac, (uint8_t *)&a, sizeof a);

  // A repeat (our answer got lost and the node sent it again): answered, but don't post twice.
  uint8_t h = r.hive - 1;
  for (int i = 0; i < 8; i++) if (recent[h][i] == r.seq && r.seq) return;
  recent[h][recentAt[h]++ & 7] = r.seq;

  portENTER_CRITICAL(&qLock);
  if (qLen == QUEUE_MAX) { qHead = (qHead + 1) % QUEUE_MAX; qLen--; }   // full: drop the oldest
  Pending &p = q[(qHead + qLen) % QUEUE_MAX];
  p.r = r; p.gotMs = millis(); p.rssi = rssi;
  qLen++;
  portEXIT_CRITICAL(&qLock);
}

// ---------- outdoor probe (read once a minute; the latest goes out with each hive reading) ----------
float outdoorC = NAN;
uint32_t outdoorAt = 0;
#if USE_OUTDOOR_PROBE
OneWire outdoorBus(PIN_OUTDOOR);
DallasTemperature outdoor(&outdoorBus);
void outdoorTick() {
  static uint32_t asked = 0; static bool waiting = false;
  if (!waiting && (millis() - asked > 60000 || !asked)) { outdoor.requestTemperatures(); asked = millis(); waiting = true; return; }
  if (waiting && millis() - asked > 800) {                    // 12-bit conversion takes 750 ms
    waiting = false;
    float c = outdoor.getTempCByIndex(0);
    if (c != DEVICE_DISCONNECTED_C && c > -60 && c < 70 && c != 85.0f) { outdoorC = c; outdoorAt = millis(); }
  }
}
#else
void outdoorTick() {}
#endif

// ---------- helpers ----------
bool timeOk() { return time(nullptr) > 1700000000; }

// Rough charge left in a Li-ion cell from its resting voltage.
int batteryPct(uint16_t mv) {
  static const uint16_t v[] = {3300, 3500, 3600, 3700, 3750, 3800, 3850, 3900, 4000, 4100, 4200};
  static const uint8_t  p[] = {   0,    5,   10,   20,   30,   40,   50,   60,   75,   90,  100};
  if (mv <= v[0]) return 0;
  for (int i = 1; i < 11; i++) if (mv <= v[i]) return p[i-1] + (p[i] - p[i-1]) * (mv - v[i-1]) / (v[i] - v[i-1]);
  return 100;
}

// Turn one reading into an Upload and hand it to the backend chosen in config.h.
// true = done (stored, or dropped as hopeless).
bool postOne(const Pending &p) {
  const HiveReading &r = p.r;
  const HiveCfg *c = hiveCfg(r.hive);
  if (!c) return true;

  Upload u = {};
  // When was it measured? Needs the internet clock unless it's fresh.
  uint32_t ageSec = r.ageSec + (millis() - p.gotMs) / 1000;
  if (timeOk()) {
    time_t t = time(nullptr) - ageSec; struct tm g; gmtime_r(&t, &g);
    char b[24]; strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%SZ", &g); u.when = b;
  } else if (ageSec > 120) return false;            // wait for the clock

  // Names come from the node (set in the app over Bluetooth); config.h's name is the fallback.
  auto txt = [](const char *f, size_t n) { char b[32]; size_t k = n < sizeof b ? n : sizeof b - 1; memcpy(b, f, k); b[k] = 0; return String(b); };
  u.hive = r.hive; u.seq = r.seq; u.token = c->writeKey;
  u.name = txt(r.name, sizeof r.name); if (!u.name.length()) u.name = c->name;
  u.p1 = txt(r.p1, sizeof r.p1); u.p2 = txt(r.p2, sizeof r.p2);
  u.fw = String(r.fwMajor) + "." + String(r.fwMinor);
  u.hasT1 = r.flags & RF_T1;      u.t1 = r.t1 / 100.0f;
  u.hasT2 = r.flags & RF_T2;      u.t2 = r.t2 / 100.0f;
  u.hasKg = r.flags & RF_WEIGHT;  u.kg = r.weightG / 1000.0f;
  u.hasBatt = r.flags & RF_BATT;  u.volts = r.battMv / 1000.0f; u.pct = batteryPct(r.battMv);
  u.hasRssi = p.rssi != 0;        u.rssi = p.rssi;
  // Outdoor temperature only goes with fresh readings (a saved-up one is from another time).
  u.hasOut = !isnan(outdoorC) && millis() - outdoorAt < 10UL * 60000 && ageSec < 15 * 60;
  u.outdoor = outdoorC;
  u.tempMin = TEMP_MINUTES; u.weightMin = WEIGHT_MINUTES;
  u.lowBatt = r.flags & RF_LOWBATT; u.noCal = r.flags & RF_NOCAL;
  return backendPost(u);
}

// ---------- WiFi ----------
uint32_t wifiTry = 0;
void wifiKeepUp() {
  if (WiFi.status() == WL_CONNECTED) return;
  if (millis() - wifiTry < 30000 && wifiTry) return;
  wifiTry = millis();
  Serial.println("Connecting to WiFi...");
  WiFi.disconnect();
  WiFi.begin(WIFI_SSID, WIFI_PASS);
}

void setup() {
  Serial.begin(115200);
  delay(1000);
#ifdef ARDUINO_XIAO_ESP32C6
  pinMode(3, OUTPUT); digitalWrite(3, LOW);          // XIAO C6: power the antenna switch
  pinMode(14, OUTPUT); digitalWrite(14, USE_EXTERNAL_ANTENNA ? HIGH : LOW);   // HIGH = u.FL socket
#endif
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);                              // radio always listening, or ESP-NOW messages get missed
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  wifiTry = millis();
  if (esp_now_init() != ESP_OK) { Serial.println("ESP-NOW failed to start. Restarting."); delay(2000); ESP.restart(); }
  esp_now_register_recv_cb(onRecv);
  configTime(0, 0, "pool.ntp.org", "time.google.com");
#if USE_OUTDOOR_PROBE
  outdoor.begin();
  outdoor.setWaitForConversion(false);
  Serial.printf("Outdoor probe: %d found on D4\n", outdoor.getDeviceCount());
#endif
  Serial.printf("\nHive hub. MAC %s. Waiting for WiFi '%s'...\n", WiFi.macAddress().c_str(), WIFI_SSID);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) delay(200);
  if (WiFi.status() == WL_CONNECTED) Serial.printf("WiFi OK, channel %u, signal %d dBm\n", wifiChannel(), WiFi.RSSI());
  else Serial.println("No WiFi yet. Readings will wait here until it connects.");
}

void loop() {
  wifiKeepUp();
  outdoorTick();
  static uint8_t lastCh = 0;
  if (WiFi.status() == WL_CONNECTED && wifiChannel() != lastCh) { lastCh = wifiChannel(); Serial.printf("On WiFi channel %u\n", lastCh); }

  if (qLen && WiFi.status() == WL_CONNECTED && millis() - lastPost >= BACKEND_GAP_MS) {
    Pending p;
    portENTER_CRITICAL(&qLock); p = q[qHead]; portEXIT_CRITICAL(&qLock);
    lastPost = millis();
    if (postOne(p)) {
      portENTER_CRITICAL(&qLock);
      if (qLen && q[qHead].r.seq == p.r.seq && q[qHead].r.hive == p.r.hive) { qHead = (qHead + 1) % QUEUE_MAX; qLen--; }
      portEXIT_CRITICAL(&qLock);
      Serial.printf("%d waiting\n", qLen);
    }
  }
  delay(20);
}
