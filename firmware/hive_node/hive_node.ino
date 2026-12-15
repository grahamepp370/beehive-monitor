// Hive Node: Seeed XIAO ESP32-C6 on an 18650, out at the hive.
//
// Every TEMP_MINUTES it wakes, reads the two DS18B20 probes and the battery, and every
// WEIGHT_MINUTES it also weighs the hive (4 load cells into one HX711). It sends the
// readings by ESP-NOW to the hub in the house, waits for the hub to say "got it", and goes
// back to deep sleep. Readings the hub doesn't answer are kept and sent later.
//
// Channel matching: ESP-NOW only works when both boards are on the same WiFi channel, and the
// hub must use whatever channel the house router picks. So the node remembers the channel that
// worked last time, and if the hub stops answering it tries channels 1 to 13 until it does.
// Nothing to set by hand; if the router changes channel the node follows on its next wake.
//
// Setup from the phone: press the Setup button on the box (or RESET) and connect from the
// Swarm Spy app's Setup tab within 5 minutes: live readings, tare, set the weight in lb.
// Setup over USB (same things, plus probe check): Serial Monitor at 115200, press RESET and
// type m within 10 seconds. See docs/calibration.md.
//
// Board: "XIAO_ESP32C6" from the esp32 board package (Espressif) 3.x.
// Libraries: OneWire, DallasTemperature (Library Manager). The HX711 is read directly.

#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_now.h>
#include <esp_sleep.h>
#include <driver/gpio.h>
#include <driver/rtc_io.h>
#include <soc/soc_caps.h>
#include <Preferences.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <sys/time.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include "config.h"
#include "hive_protocol.h"

#define FW_MAJOR 1
#define FW_MINOR 1

// ---------- kept in RTC memory through deep sleep (lost if the battery comes out) ----------
#define STATE_MAGIC 0xBEE51DE1UL
struct Saved { HiveReading r; uint32_t stamp; };   // stamp = RTC clock seconds when measured
RTC_DATA_ATTR uint32_t stMagic;
RTC_DATA_ATTR uint8_t  stChannel;        // channel the hub answered on last time (0 = unknown)
RTC_DATA_ATTR uint8_t  stHub[6];         // the hub's MAC once it has answered
RTC_DATA_ATTR bool     stHubKnown;
RTC_DATA_ATTR uint16_t stSeq;
RTC_DATA_ATTR uint32_t stWakes;
RTC_DATA_ATTR uint16_t stTempMin, stWeightMin;
RTC_DATA_ATTR uint16_t stFails;          // wakes in a row the hub didn't answer
RTC_DATA_ATTR uint8_t  stCount;          // readings waiting to be sent
RTC_DATA_ATTR Saved    stLog[BACKLOG_MAX];

// ---------- scale calibration, kept in flash ----------
Preferences prefs;
// Set from the app over Bluetooth, kept in flash. hiveNo starts as HIVE_NUMBER in config.h.
uint8_t hiveNo = HIVE_NUMBER;
String hiveName, probe1Name, probe2Name, tsChannel, tsReadKey;
int32_t calOffset = 0;      // raw HX711 value with the empty platform
float   calPerKg  = 0;      // raw counts per kg (0 = not calibrated)
float   battCal   = BATT_CAL_DEFAULT;   // battery reading correction (meter / ADC), set from the app

OneWire ow(PIN_ONEWIRE);
DallasTemperature ds(&ow);
DeviceAddress probe[2];
int probes = 0;

static const uint8_t BCAST[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
volatile bool ackGot = false;
volatile uint16_t ackSeq = 0;
HiveAck ackMsg;
uint8_t ackMac[6];

uint32_t nowSec() { struct timeval tv; gettimeofday(&tv, nullptr); return tv.tv_sec; }

// =====================================================================================
// HX711
// =====================================================================================
void hxSleep() {                       // SCK high for >60 µs = power down (excitation off too)
  pinMode(PIN_HX_SCK, OUTPUT);
  digitalWrite(PIN_HX_SCK, HIGH);
}
void hxWake() {
  gpio_hold_dis((gpio_num_t)PIN_HX_SCK);
  pinMode(PIN_HX_DOUT, INPUT);
  pinMode(PIN_HX_SCK, OUTPUT);
  digitalWrite(PIN_HX_SCK, LOW);
}
// One 24-bit reading, channel A gain 128. false if the HX711 never became ready.
bool hxRead(int32_t &out, uint32_t timeoutMs) {
  uint32_t t0 = millis();
  while (digitalRead(PIN_HX_DOUT) == HIGH) { if (millis() - t0 > timeoutMs) return false; delay(1); }
  uint32_t v = 0;
  noInterrupts();                      // SCK must not stay high > 60 µs or the HX711 powers down
  for (int i = 0; i < 24; i++) {
    digitalWrite(PIN_HX_SCK, HIGH); delayMicroseconds(1);
    v = (v << 1) | (digitalRead(PIN_HX_DOUT) ? 1 : 0);
    digitalWrite(PIN_HX_SCK, LOW);  delayMicroseconds(1);
  }
  digitalWrite(PIN_HX_SCK, HIGH); delayMicroseconds(1);   // 25th pulse: channel A, gain 128 next time
  digitalWrite(PIN_HX_SCK, LOW);
  interrupts();
  if (v & 0x800000) v |= 0xFF000000;   // sign-extend
  out = (int32_t)v;
  return true;
}
// Average of n readings, ignoring the highest and lowest quarter (wind gusts, a bee landing...).
bool hxAverage(int n, int32_t &out) {
  if (n > 64) n = 64;
  int32_t v[64]; int got = 0;
  for (int i = 0; i < n; i++) { int32_t x; if (hxRead(x, 300)) v[got++] = x; }
  if (got < 3) return false;
  for (int i = 1; i < got; i++) { int32_t k = v[i]; int j = i - 1; while (j >= 0 && v[j] > k) { v[j+1] = v[j]; j--; } v[j+1] = k; }
  int a = got / 4, b = got - got / 4;
  int64_t s = 0; for (int i = a; i < b; i++) s += v[i];
  out = (int32_t)(s / (b - a));
  return true;
}
// Wake the HX711, let it settle, average, power it down again.
bool weighRaw(int n, int32_t &raw) {
  hxWake();
  delay(HX_SETTLE_MS);
  int32_t dump; hxRead(dump, 600); hxRead(dump, 300);   // first readings after power-up are not settled
  bool ok = hxAverage(n, raw);
  hxSleep();
  return ok;
}
float rawToKg(int32_t raw) { return calPerKg ? (raw - calOffset) / calPerKg : NAN; }

// =====================================================================================
// DS18B20 probes: always in the same order (sorted by their built-in address)
// =====================================================================================
void findProbes() {
  ds.begin();
  probes = 0;
  DeviceAddress a;
  ow.reset_search();
  while (probes < 2 && ow.search(a)) {
    if (OneWire::crc8(a, 7) != a[7] || a[0] != 0x28) continue;
    memcpy(probe[probes++], a, 8);
  }
  if (probes == 2 && memcmp(probe[0], probe[1], 8) > 0) { DeviceAddress t; memcpy(t, probe[0], 8); memcpy(probe[0], probe[1], 8); memcpy(probe[1], t, 8); }
  for (int i = 0; i < probes; i++) ds.setResolution(probe[i], DS_RESOLUTION);
  ds.setWaitForConversion(false);
}
uint32_t convMs() { return 750 >> (12 - DS_RESOLUTION); }
float probeC(int i) {
  if (i >= probes) return NAN;
  float c = ds.getTempC(probe[i]);
  return (c == DEVICE_DISCONNECTED_C || c < -55 || c > 125) ? NAN : c;
}
String addrStr(const DeviceAddress a) { char b[24]; snprintf(b, sizeof b, "%02X%02X%02X%02X%02X%02X%02X%02X", a[0],a[1],a[2],a[3],a[4],a[5],a[6],a[7]); return b; }

// =====================================================================================
// Battery
// =====================================================================================
uint16_t batteryMv() {
  // analogRead sets the pin up itself, at 11 dB (0 to ~3.1 V), the core's default.
  uint32_t s = 0;
  for (int i = 0; i < 16; i++) s += analogReadMilliVolts(PIN_BATT);
  uint32_t mv = (uint32_t)(s / 16 * BATT_DIVIDER * battCal);
  return mv < 1000 ? 0 : mv;           // 0 = divider not fitted
}

// =====================================================================================
// ESP-NOW
// =====================================================================================
void onRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {   // esp32 core 3.x
  const uint8_t *mac = info->src_addr;
  if (len != sizeof(HiveAck)) return;
  HiveAck a; memcpy(&a, data, sizeof a);
  if (a.magic != HIVE_MAGIC || a.proto != HIVE_PROTO || a.type != MSG_ACK || a.netId != NET_ID || a.hive != hiveNo) return;
  ackMsg = a; memcpy(ackMac, mac, 6); ackSeq = a.seq; ackGot = true;
}

void addPeer(const uint8_t *mac) {
  if (esp_now_is_peer_exist(mac)) return;
  esp_now_peer_info_t p = {};
  memcpy(p.peer_addr, mac, 6);
  p.channel = 0;                       // 0 = whatever channel the radio is on now
  p.ifidx = WIFI_IF_STA;
  p.encrypt = false;
  esp_now_add_peer(&p);
}

bool radioOn = false;
void radioStart() {
  if (radioOn) return;
  // XIAO ESP32-C6 antenna switch: GPIO3 low powers it, GPIO14 picks the antenna.
  pinMode(3, OUTPUT);  digitalWrite(3, LOW);
  pinMode(14, OUTPUT); digitalWrite(14, USE_EXTERNAL_ANTENNA ? HIGH : LOW);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();                   // never join a network; ESP-NOW only
  esp_now_init();
  esp_now_register_recv_cb(onRecv);
  addPeer(BCAST);
  if (stHubKnown) addPeer(stHub);
  radioOn = true;
}
void radioStop() {
  if (!radioOn) return;
  esp_now_deinit();
  WiFi.mode(WIFI_OFF);
  radioOn = false;
}
void setChannel(uint8_t ch) { esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE); }

// Send one reading on the current channel; true when the hub answers.
// To the hub's own address when we know it (the radio retries those by itself), else to everyone.
bool sendOnce(HiveReading &r, int tries, bool bcast) {
  const uint8_t *to = (stHubKnown && !bcast) ? stHub : BCAST;
  for (int t = 0; t < tries; t++) {
    ackGot = false;
    esp_now_send(to, (uint8_t *)&r, sizeof r);
    uint32_t t0 = millis();
    while (millis() - t0 < 60) {
      if (ackGot && ackSeq == r.seq) return true;
      delay(2);
    }
  }
  return false;
}
void learnFromAck() {
  if (!stHubKnown || memcmp(stHub, ackMac, 6)) { memcpy(stHub, ackMac, 6); stHubKnown = true; addPeer(stHub); }
  if (ackMsg.channel >= 1 && ackMsg.channel <= 14) stChannel = ackMsg.channel;
  if (ackMsg.tempMin)   stTempMin   = constrain(ackMsg.tempMin, 5, 1440);
  if (ackMsg.weightMin) stWeightMin = constrain(ackMsg.weightMin, 5, 10080);
}
// Find the hub: last good channel first, then 1..13. The scan shouts to everyone, so a
// replacement hub (different address) is found too. Returns true if it answered.
bool reachHub(HiveReading &r, bool fullScan) {
  if (stChannel) {
    setChannel(stChannel);
    if (sendOnce(r, 3, false) || (fullScan && sendOnce(r, 1, true))) { learnFromAck(); return true; }
  }
  if (!fullScan) return false;
  for (uint8_t ch = 1; ch <= 13; ch++) {
    if (ch == stChannel) continue;
    setChannel(ch);
    if (sendOnce(r, 2, true)) { learnFromAck(); Serial.printf("Hub found on channel %u\n", ch); return true; }
  }
  return false;
}

// Send everything waiting, oldest first. Stops at the first one the hub doesn't take.
int sendBacklog(bool fullScan) {
  int sent = 0;
  radioStart();
  while (stCount) {
    HiveReading r = stLog[0].r;
    strlcpy(r.name, hiveName.c_str(), sizeof r.name);       // names go with every reading,
    strlcpy(r.p1, probe1Name.c_str(), sizeof r.p1);         // so a rename shows up on the next one
    strlcpy(r.p2, probe2Name.c_str(), sizeof r.p2);
    r.hive = hiveNo;
    uint32_t now = nowSec();
    r.ageSec = now > stLog[0].stamp ? now - stLog[0].stamp : 0;
    if (!(sent ? sendOnce(r, 3, false) : reachHub(r, fullScan))) break;
    if (sent) learnFromAck();
    memmove(&stLog[0], &stLog[1], sizeof(Saved) * (stCount - 1));
    stCount--; sent++;
  }
  return sent;
}

void keep(const HiveReading &r) {
  if (stCount == BACKLOG_MAX) { memmove(&stLog[0], &stLog[1], sizeof(Saved) * (BACKLOG_MAX - 1)); stCount--; }
  stLog[stCount].r = r; stLog[stCount].stamp = nowSec(); stCount++;
}

// =====================================================================================
// One measurement
// =====================================================================================
HiveReading measure(bool withWeight) {
  HiveReading r = {};
  r.magic = HIVE_MAGIC; r.proto = HIVE_PROTO; r.type = MSG_READING; r.hive = hiveNo;
  r.netId = NET_ID; r.seq = ++stSeq; r.fwMajor = FW_MAJOR; r.fwMinor = FW_MINOR;

  if (probes) ds.requestTemperatures();          // converts while we do the rest
  uint32_t t0 = millis();

  r.battMv = batteryMv();
  if (r.battMv) r.flags |= RF_BATT;
  if (r.battMv && r.battMv < BATT_LOW_MV) r.flags |= RF_LOWBATT;

  if (withWeight) {
    if (!calPerKg) r.flags |= RF_NOCAL;
    int32_t raw;
    if (weighRaw(WEIGHT_SAMPLES, raw) && calPerKg) {
      float kg = rawToKg(raw);
      r.weightG = (int32_t)lroundf(kg * 1000);
      r.flags |= RF_WEIGHT;
    }
  }

  while (probes && millis() - t0 < convMs() + 20) delay(5);
  float c1 = probeC(0), c2 = probeC(1);
  if (!isnan(c1)) { r.t1 = (int16_t)lroundf(c1 * 100); r.flags |= RF_T1; }
  if (!isnan(c2)) { r.t2 = (int16_t)lroundf(c2 * 100); r.flags |= RF_T2; }
  return r;
}

void printReading(const HiveReading &r) {
  Serial.printf("#%u  T1 %s  T2 %s  weight %s  battery %s\n", r.seq,
    r.flags & RF_T1 ? String(r.t1 / 100.0, 2).c_str() : "--",
    r.flags & RF_T2 ? String(r.t2 / 100.0, 2).c_str() : "--",
    r.flags & RF_WEIGHT ? (String(r.weightG / 1000.0, 2) + " kg").c_str() : (r.flags & RF_NOCAL ? "not calibrated" : "--"),
    r.flags & RF_BATT ? (String(r.battMv / 1000.0, 2) + " V").c_str() : "--");
}

// =====================================================================================
// Setup menu over USB
// =====================================================================================
void loadCal() {
  prefs.begin("hive", true);
  calOffset = prefs.getInt("off", 0);
  calPerKg  = prefs.getFloat("perkg", 0);
  battCal   = prefs.getFloat("bcal", BATT_CAL_DEFAULT);
  if (!(battCal > 0.8f && battCal < 1.25f)) battCal = BATT_CAL_DEFAULT;
  hiveNo     = prefs.getUChar("no", HIVE_NUMBER);
  hiveName   = prefs.getString("name", "Hive " + String(hiveNo));
  probe1Name = prefs.getString("p1", "Probe 1");
  probe2Name = prefs.getString("p2", "Probe 2");
  tsChannel  = prefs.getString("ch", "");
  tsReadKey  = prefs.getString("key", "");
  prefs.end();
}
void saveNames() {
  prefs.begin("hive", false);
  prefs.putUChar("no", hiveNo);
  prefs.putString("name", hiveName); prefs.putString("p1", probe1Name); prefs.putString("p2", probe2Name);
  prefs.putString("ch", tsChannel);  prefs.putString("key", tsReadKey);
  prefs.end();
}
void saveCal() {
  prefs.begin("hive", false);
  prefs.putInt("off", calOffset);
  prefs.putFloat("perkg", calPerKg);
  prefs.end();
}
String readLine(uint32_t timeoutMs) {
  String s; uint32_t t0 = millis();
  while (millis() - t0 < timeoutMs) {
    while (Serial.available()) {
      char c = Serial.read();
      if (c == '\n' || c == '\r') { if (s.length()) { s.trim(); return s; } }
      else s += c;
    }
    delay(10);
  }
  s.trim(); return s;
}
void help() {
  Serial.println(F("\n--- Hive node setup ---"));
  Serial.println(F("  read        one full reading (temperatures, weight, battery)"));
  Serial.println(F("  watch       live weight every second (any key stops) - for the corner test"));
  Serial.println(F("  tare        zero the scale. Platform empty (top board only), nothing on it"));
  Serial.println(F("  cal 20.5    calibrate with a known weight in kg sitting in the middle of the platform"));
  Serial.println(F("  setkg 48.2  nudge the scale so it reads this now (hive on, weight known)"));
  Serial.println(F("  probes      list the temperature probes (warm one in your hand to see which is which)"));
  Serial.println(F("  send        measure and send to the hub now, and say which channel worked"));
  Serial.println(F("  status      calibration, hub, channel, intervals, readings waiting"));
  Serial.println(F("  exit        leave the menu and start normal sleeping"));
}
void status() {
  Serial.printf("Firmware %d.%d, hive %d, net id 0x%08lX\n", FW_MAJOR, FW_MINOR, hiveNo, (unsigned long)NET_ID);
  Serial.printf("This node's MAC: %s\n", WiFi.macAddress().c_str());
  Serial.printf("Scale: %s (offset %ld, %.2f counts per kg)\n", calPerKg ? "calibrated" : "NOT calibrated", (long)calOffset, calPerKg);
  if (stHubKnown) Serial.printf("Hub %02X:%02X:%02X:%02X:%02X:%02X on channel %u\n", stHub[0],stHub[1],stHub[2],stHub[3],stHub[4],stHub[5], stChannel);
  else Serial.println("Hub not found yet");
  Serial.printf("Temperature every %u min, weight every %u min. %u readings waiting to send.\n", stTempMin, stWeightMin, stCount);
}
void menu() {
  help();
  uint32_t idle = millis();
  while (millis() - idle < 10UL * 60 * 1000) {          // leaves by itself after 10 quiet minutes
    Serial.print(F("> "));
    String cmd = readLine(60000);
    if (!cmd.length()) continue;
    idle = millis();
    Serial.println(cmd);
    String arg = cmd.indexOf(' ') > 0 ? cmd.substring(cmd.indexOf(' ') + 1) : "";
    String c = cmd.indexOf(' ') > 0 ? cmd.substring(0, cmd.indexOf(' ')) : cmd;
    c.toLowerCase();
    if (c == "read" || c == "r") {
      HiveReading r = measure(true); stSeq--; printReading(r);
      int32_t raw; if (weighRaw(WEIGHT_SAMPLES, raw)) Serial.printf("HX711 raw %ld\n", (long)raw); else Serial.println("HX711 not answering: check DT/SCK/VCC/GND");
    } else if (c == "watch") {
      hxWake(); delay(HX_SETTLE_MS);
      while (Serial.available()) Serial.read();          // drop the rest of the typed line
      while (!Serial.available()) {
        int32_t raw; if (hxAverage(10, raw)) Serial.printf("raw %ld   %s\n", (long)raw, calPerKg ? (String(rawToKg(raw), 2) + " kg").c_str() : "(not calibrated)");
        else Serial.println("HX711 not answering");
      }
      while (Serial.available()) Serial.read();
      hxSleep();
    } else if (c == "tare") {
      Serial.println("Taring... keep everything off the platform.");
      int32_t raw; if (weighRaw(48, raw)) { calOffset = raw; saveCal(); Serial.printf("Zero set (raw %ld). Saved.\n", (long)raw); }
      else Serial.println("HX711 not answering.");
    } else if (c == "cal") {
      float kg = arg.toFloat();
      if (kg <= 0) { Serial.println("Give the weight in kg, e.g. cal 20.5"); continue; }
      int32_t raw; if (!weighRaw(48, raw)) { Serial.println("HX711 not answering."); continue; }
      float per = (raw - calOffset) / kg;
      if (fabsf(per) < 50) { Serial.println("Hardly any change from zero. Did you tare first, and is the weight on? Check the wiring."); continue; }
      calPerKg = per; saveCal();
      Serial.printf("Calibrated: %.2f counts per kg. Saved. Now reads %.2f kg.\n", per, rawToKg(raw));
    } else if (c == "setkg") {
      float kg = arg.toFloat();
      if (!calPerKg || kg <= 0) { Serial.println("Calibrate first, then setkg <kg>."); continue; }
      int32_t raw; if (!weighRaw(48, raw)) { Serial.println("HX711 not answering."); continue; }
      calOffset = raw - (int32_t)lroundf(kg * calPerKg); saveCal();
      Serial.printf("Zero moved. Now reads %.2f kg. Saved.\n", rawToKg(raw));
    } else if (c == "probes") {
      findProbes();
      Serial.printf("%d probe(s) found%s\n", probes, probes < 2 ? " (expected 2: check the 4.7k pull-up and wiring)" : "");
      ds.setWaitForConversion(true); ds.requestTemperatures(); ds.setWaitForConversion(false);
      for (int i = 0; i < probes; i++) Serial.printf("  Probe %d  %s  %.2f °C\n", i + 1, addrStr(probe[i]).c_str(), probeC(i));
    } else if (c == "send") {
      HiveReading r = measure(true); printReading(r); keep(r);
      int n = sendBacklog(true);
      Serial.println(n ? ("Sent " + String(n) + " reading(s). Hub is on channel " + String(stChannel) + ".") : String("The hub did not answer on any channel. Is it powered and on WiFi? Same NET_ID?"));
      radioStop();
    } else if (c == "status") status();
    else if (c == "exit" || c == "sleep") break;
    else help();
  }
  Serial.println("Leaving setup. Normal readings from now on.");
}

// =====================================================================================
// Bluetooth setup (the Swarm Spy app's Setup tab). Press the Setup button on the box (or
// RESET): the node stays awake for SETUP_MINUTES, shows live readings to the app, and takes
// tare / set-weight / calibrate commands. Commands are plain text lines, like the coop monitor.
// =====================================================================================
#define BLE_SVC "68697665-0000-4b5a-9e1a-73776172796d"
#define BLE_CMD "68697665-0001-4b5a-9e1a-73776172796d"
#define BLE_STA "68697665-0002-4b5a-9e1a-73776172796d"
#define BLE_CFG "68697665-0003-4b5a-9e1a-73776172796d"
BLECharacteristic *bleSta = nullptr, *bleCfg = nullptr;
volatile bool bleConnected = false;
String bleMsg = "Ready.";
QueueHandle_t bleQ = nullptr;                  // commands from the app, handled in order
struct BleLine { char s[200]; };
uint32_t bleActive = 0;      // millis() of the last connect or command

class SrvCb : public BLEServerCallbacks {
  void onConnect(BLEServer *s) override { bleConnected = true; bleActive = millis(); }
  void onDisconnect(BLEServer *s) override { bleConnected = false; bleActive = millis(); BLEDevice::startAdvertising(); }
};
class CmdCb : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) override {
    String v = String(c->getValue().c_str()); v.trim();
    if (!v.length() || !bleQ) return;
    BleLine l; strlcpy(l.s, v.c_str(), sizeof l.s);
    xQueueSend(bleQ, &l, 0);
  }
};

const float LB_PER_KG = 2.20462f;

// Names and the ThingSpeak channel, for the app's Setup tab. Quotes and backslashes are
// stripped when they're set, so this is always valid JSON.
void publishCfg() {
  String j = "{\"no\":" + String(hiveNo) + ",\"name\":\"" + hiveName + "\",\"p1\":\"" + probe1Name + "\",\"p2\":\"" + probe2Name +
             "\",\"ch\":\"" + tsChannel + "\",\"key\":\"" + tsReadKey + "\"}";
  bleCfg->setValue((uint8_t *)j.c_str(), j.length());
}
String cleanText(String v, unsigned maxLen) {
  String o;
  for (unsigned i = 0; i < v.length() && o.length() < maxLen; i++) { char c = v[i]; if (c >= 32 && c < 127 && c != '"' && c != '\\' && c != ';' && c != '=') o += c; }
  o.trim(); return o;
}

void bleSetup() {
  char name[24]; snprintf(name, sizeof name, "SwarmSpy Hive %d", hiveNo);
  if (!bleQ) bleQ = xQueueCreate(16, sizeof(BleLine));
  BLEDevice::init(name);
  BLEServer *srv = BLEDevice::createServer();
  srv->setCallbacks(new SrvCb());
  BLEService *svc = srv->createService(BLE_SVC);
  BLECharacteristic *cmd = svc->createCharacteristic(BLE_CMD, BLECharacteristic::PROPERTY_WRITE);
  cmd->setCallbacks(new CmdCb());
  bleSta = svc->createCharacteristic(BLE_STA, BLECharacteristic::PROPERTY_READ);   // the app polls it
  bleCfg = svc->createCharacteristic(BLE_CFG, BLECharacteristic::PROPERTY_READ);
  publishCfg();
  svc->start();
  BLEAdvertising *adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(BLE_SVC);
  adv->setScanResponse(true);
  BLEDevice::startAdvertising();
  Serial.printf("Bluetooth setup on as '%s' for %d minutes.\n", name, SETUP_MINUTES);

  hxWake(); delay(HX_SETTLE_MS);
  bleActive = millis();
  uint32_t lastTemp = 0;
  float c1 = NAN, c2 = NAN, kg = NAN;
  int32_t raw = 0; bool rawOk = false;
  for (;;) {
    uint32_t limit = (bleConnected ? 20UL : (uint32_t)SETUP_MINUTES) * 60000UL;
    if (millis() - bleActive > limit) break;

    // live readings: weight every loop (~0.6 s), temperatures every 3 s
    int32_t r; if (hxAverage(6, r)) { raw = r; rawOk = true; kg = rawToKg(r); } else rawOk = false;
    if (probes && millis() - lastTemp > 3000) {
      if (lastTemp) { c1 = probeC(0); c2 = probeC(1); }
      ds.requestTemperatures(); lastTemp = millis();
    }

    String c;
    BleLine l;
    if (xQueueReceive(bleQ, &l, 0) == pdTRUE) c = l.s;
    if (c.length()) {
      bleActive = millis();
      int eq = c.indexOf('='); String k = eq > 0 ? c.substring(0, eq) : c; float v = eq > 0 ? c.substring(eq + 1).toFloat() : 0;
      int32_t a;
      if (k == "tare") {
        if (hxAverage(48, a)) { calOffset = a; saveCal(); bleMsg = "Scale zeroed."; } else bleMsg = "The scale isn't answering. Check the HX711 wiring.";
      } else if (k == "setlb" || k == "setkg") {
        float want = k == "setlb" ? v / LB_PER_KG : v;
        if (v <= 0) bleMsg = "Enter the weight.";
        else if (!calPerKg) {                 // never calibrated: after a tare, this IS the calibration
          if (!hxAverage(48, a)) bleMsg = "The scale isn't answering.";
          else { float per = (a - calOffset) / want;
            if (fabsf(per) < 50) bleMsg = "Hardly any change from zero. Tare with the platform empty first, then put the weight on.";
            else { calPerKg = per; saveCal(); bleMsg = "Calibrated and saved."; } }
        }
        else if (hxAverage(48, a)) { calOffset = a - (int32_t)lroundf(want * calPerKg); saveCal(); bleMsg = "Weight set. Calibration kept."; }
        else bleMsg = "The scale isn't answering.";
      } else if (k == "callb" || k == "calkg") {
        float known = k == "callb" ? v / LB_PER_KG : v;
        if (known <= 0) bleMsg = "Enter the known weight.";
        else if (!hxAverage(48, a)) bleMsg = "The scale isn't answering.";
        else { float per = (a - calOffset) / known;
          if (fabsf(per) < 50) bleMsg = "Hardly any change from zero. Tare with the platform empty first, then put the weight on.";
          else { calPerKg = per; saveCal(); bleMsg = "Calibrated and saved."; } }
      } else if (k == "batt") {             // "batt=4.12": the battery voltage measured with a meter
        float raw = batteryMv() / battCal / 1000.0f;
        if (raw < 1.0f) bleMsg = "No battery reading. Is the divider on D0 fitted?";
        else if (v / raw < 0.8f || v / raw > 1.25f) bleMsg = "That's too far from what it reads (" + String(raw, 2) + " V). Check the meter and try again.";
        else { battCal = v / raw; prefs.begin("hive", false); prefs.putFloat("bcal", battCal); prefs.end();
               bleMsg = "Battery reading corrected and saved (now " + String(batteryMv() / 1000.0f, 2) + " V)."; }
      } else if (k == "send") {
        hxSleep();
        HiveReading m = measure(true); keep(m);
        int n = sendBacklog(true); radioStop();
        bleMsg = n ? String("Sent to the hub on WiFi channel " + String(stChannel) + ".") : String("The hub didn't answer. Is it plugged in and on WiFi?");
        hxWake(); delay(HX_SETTLE_MS);
      } else if (k == "name" || k == "p1" || k == "p2" || k == "ch" || k == "key" || k == "hive") {
        String val = eq > 0 ? c.substring(eq + 1) : "";
        if (k == "name") hiveName = cleanText(val, 23);
        else if (k == "p1") probe1Name = cleanText(val, 15);
        else if (k == "p2") probe2Name = cleanText(val, 15);
        else if (k == "ch") tsChannel = cleanText(val, 12);
        else if (k == "key") tsReadKey = cleanText(val, 20);
        else if (v >= 1 && v <= 8) hiveNo = (uint8_t)v;
        if (!hiveName.length()) hiveName = "Hive " + String(hiveNo);
        saveNames(); publishCfg();
        bleMsg = "Saved. Names reach the charts with the next reading.";
      } else if (k == "sleep") { bleMsg = "Going to sleep."; break; }
      else bleMsg = "Unknown command.";
      Serial.println(bleMsg);
    }

    char js[320];
    uint32_t left = (limit - min<uint32_t>(limit, millis() - bleActive)) / 1000;
    uint16_t mv = batteryMv();
    String m = bleMsg; m.replace("\"", "'");
    snprintf(js, sizeof js,
      "{\"n\":%d,\"fw\":\"%d.%d\",\"t1\":%s,\"t2\":%s,\"kg\":%s,\"raw\":%ld,\"cal\":%d,\"mv\":%u,\"ch\":%u,\"hub\":%d,\"left\":%lu,\"m\":\"%s\"}",
      hiveNo, FW_MAJOR, FW_MINOR,
      isnan(c1) ? "null" : String(c1, 2).c_str(), isnan(c2) ? "null" : String(c2, 2).c_str(),
      (rawOk && calPerKg) ? String(kg, 3).c_str() : "null", (long)raw, calPerKg ? 1 : 0, mv, stChannel, stHubKnown ? 1 : 0,
      (unsigned long)left, m.c_str());
    bleSta->setValue((uint8_t *)js, strlen(js));
  }
  hxSleep();
  BLEDevice::deinit(false);
  Serial.println("Bluetooth setup finished.");
}

// =====================================================================================
void setup() {
  setCpuFrequencyMhz(80);              // plenty for this, and the radio still works
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT && ARDUINO_USB_MODE
  Serial.setTxTimeoutMs(0);            // don't hang when no computer is listening
#endif
  gpio_hold_dis((gpio_num_t)PIN_HX_SCK);
  hxSleep();                           // HX711 off unless we are weighing

  esp_sleep_wakeup_cause_t why = esp_sleep_get_wakeup_cause();
  bool timerWake = (why == ESP_SLEEP_WAKEUP_TIMER);
  bool buttonWake = (why == ESP_SLEEP_WAKEUP_EXT1);
  pinMode(PIN_BUTTON, INPUT_PULLUP);   // plus the external 100 kΩ pull-up if fitted
  if ((!timerWake && !buttonWake) || stMagic != STATE_MAGIC) {   // power on or RESET: start fresh
    if (stMagic != STATE_MAGIC) { stChannel = 0; stHubKnown = false; stSeq = 0; }
    stCount = 0;                       // the clock restarted, so old readings' times are lost
    stMagic = STATE_MAGIC; stWakes = 0; stFails = 0;
    stTempMin = TEMP_MINUTES; stWeightMin = WEIGHT_MINUTES;
  }
  loadCal();
  findProbes();

  if (!timerWake && !buttonWake) {
    delay(1500);                       // give the USB port time to appear
    Serial.println(F("\nHive node. Type m and Enter within 10 seconds for the USB setup menu."));
    String s = readLine(10000);
    if (s.length() && (s[0] == 'm' || s[0] == 'M')) menu();
  }
  // Setup button or RESET: Bluetooth setup for the app, then carry on as normal.
  if (!timerWake) bleSetup();

  // ---- what this wake does ----
  uint32_t every = max(1, (stWeightMin + stTempMin / 2) / stTempMin);   // weight every Nth wake
  bool weigh = (stWakes % every) == 0;

  uint16_t mv = batteryMv();
  bool low = mv && mv < BATT_LOW_MV, empty = mv && mv < BATT_EMPTY_MV;
  HiveReading r = measure(weigh && !low);   // low battery: skip the scale, it's the hungry part
  printReading(r);
  keep(r);

  // Full channel scan when the hub went missing, but only every 4th failed wake so a hub
  // that is switched off doesn't flatten the battery.
  bool fullScan = !stChannel || stFails % 4 == 0;
  int sent = sendBacklog(fullScan);
  radioStop();
  if (stCount) stFails++; else stFails = 0;
  Serial.printf("Sent %d, %u waiting, channel %u\n", sent, stCount, stChannel);

  // ---- sleep ----
  stWakes++;
  uint32_t sleepMin = empty ? 1440 : low ? max<uint32_t>(stTempMin, 180) : stTempMin;   // the hub may have just changed it
  uint64_t us = (uint64_t)sleepMin * 60ULL * 1000000ULL;
  uint64_t awake = (uint64_t)millis() * 1000ULL;
  if (timerWake && us > awake + 5000000ULL) us -= awake;   // keep the hourly rhythm
  if (buttonWake) stWakes--;                               // a button visit doesn't shift the weighing rhythm
  Serial.flush();

  hxSleep();
  gpio_hold_en((gpio_num_t)PIN_HX_SCK);                   // keep the HX711 off while we sleep
#if SOC_GPIO_SUPPORT_HOLD_IO_IN_DSLP && !SOC_GPIO_SUPPORT_HOLD_SINGLE_IO_IN_DSLP
  gpio_deep_sleep_hold_en();
#endif
  esp_sleep_enable_timer_wakeup(us);
  // Keep the Setup button pin pulled up while asleep too, so it can't float low and wake the
  // node every few minutes when the button (or its 100 kΩ resistor) isn't fitted.
  rtc_gpio_pullup_en((gpio_num_t)PIN_BUTTON);
  rtc_gpio_pulldown_dis((gpio_num_t)PIN_BUTTON);
  esp_sleep_enable_ext1_wakeup_io(1ULL << PIN_BUTTON, ESP_EXT1_WAKEUP_ANY_LOW);   // Setup button
  esp_deep_sleep_start();
}

void loop() {}
