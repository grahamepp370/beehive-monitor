// hub_ble.h: set the hub up from the Swarm Spy app's "Hub Setup" tab over Bluetooth,
// so the 120 V box never has to be opened.
//
// When Bluetooth is on (shows up as "SwarmSpy Hub"):
//   - for HUB_BLE_MINUTES after the hub is powered up (switch the outlet off and on), and
//   - whenever the hub has lost the WiFi for a minute or more (e.g. a new WiFi password).
// It stays on while the app is connected. The rest of the time it is off, so it doesn't
// compete with the hive nodes' ESP-NOW messages for the radio.
//
// Commands (written as text):  ssid=<name>  pass=<password>  k1=<Write API Key> ... k4=<key>
//   (k1=- clears hive 1)   scan (look for WiFi networks)   save (store, restart and join the WiFi)
// Status (read as JSON, the app polls it once a second): WiFi, signal, channel, hives, last post.
#pragma once
#include <BLEDevice.h>
#include <BLEServer.h>
#include "hub_settings.h"

#define HUB_BLE_MINUTES  15
#define HUB_BLE_SVC "68697665-0010-4b5a-9e1a-73776172796d"
#define HUB_BLE_CMD "68697665-0011-4b5a-9e1a-73776172796d"
#define HUB_BLE_STA "68697665-0012-4b5a-9e1a-73776172796d"
#define HUB_FW      "1.2"

BLECharacteristic *hubSta = nullptr;
volatile bool hubBleConn = false;
bool hubBleAdv = false;
uint32_t hubBleSeen = 0;                  // millis() of the last connect or command
QueueHandle_t hubBleQ = nullptr;
struct HubLine { char s[120]; };
String hubMsg = "Ready.";
String hubNets = "";                      // JSON array of nearby WiFi names after a scan
String newSsid, newPass, lastPostTxt = "none yet";
bool newSsidSet = false, newPassSet = false;
uint32_t postsOk = 0, lastPostMs = 0;

class HubSrvCb : public BLEServerCallbacks {
  void onConnect(BLEServer *) override { hubBleConn = true; hubBleSeen = millis(); }
  void onDisconnect(BLEServer *) override { hubBleConn = false; hubBleSeen = millis(); if (hubBleAdv) BLEDevice::startAdvertising(); }
};
class HubCmdCb : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) override {
    String v = String(c->getValue().c_str());
    if (!v.length() || !hubBleQ) return;
    HubLine l; strlcpy(l.s, v.c_str(), sizeof l.s);
    xQueueSend(hubBleQ, &l, 0);
  }
};

static String jEsc(const String &s) {
  String o;
  for (char c : s) { if (c == '"' || c == '\\') o += '\\'; if ((uint8_t)c >= 32) o += c; }
  return o;
}

void hubBleAdvertise(bool on) {
  if (on == hubBleAdv) return;
  hubBleAdv = on;
  if (on) { BLEDevice::startAdvertising(); Serial.println("Bluetooth setup on ('SwarmSpy Hub')."); }
  else    { BLEDevice::stopAdvertising();  Serial.println("Bluetooth setup off."); }
}

void hubBleBegin() {
  hubBleQ = xQueueCreate(12, sizeof(HubLine));
  BLEDevice::init("SwarmSpy Hub");
  BLEServer *srv = BLEDevice::createServer();
  srv->setCallbacks(new HubSrvCb());
  BLEService *svc = srv->createService(HUB_BLE_SVC);
  BLECharacteristic *cmd = svc->createCharacteristic(HUB_BLE_CMD, BLECharacteristic::PROPERTY_WRITE);
  cmd->setCallbacks(new HubCmdCb());
  hubSta = svc->createCharacteristic(HUB_BLE_STA, BLECharacteristic::PROPERTY_READ);
  svc->start();
  BLEAdvertising *adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(HUB_BLE_SVC);
  adv->setScanResponse(true);
  hubBleSeen = millis();
  hubBleAdvertise(true);
}

static void hubPublish() {
  if (!hubSta) return;
  bool up = WiFi.status() == WL_CONNECTED;
  String j = "{\"fw\":\"" HUB_FW "\",\"ssid\":\"" + jEsc(wifiSsid) + "\",\"pass\":" + (wifiPass.length() ? "1" : "0") +
             ",\"wifi\":" + (up ? "1" : "0");
  if (up) { uint8_t ch; wifi_second_chan_t s2; esp_wifi_get_channel(&ch, &s2); j += ",\"rssi\":" + String(WiFi.RSSI()) + ",\"ch\":" + String(ch); }
  j += ",\"hives\":[";
  bool first = true;
  for (uint8_t n = 1; n <= SETUP_HIVES; n++) {
    const char *k = keyFor(n); if (!k[0]) continue;
    if (!first) j += ","; first = false;
    j += "{\"n\":" + String(n) + ",\"end\":\"" + jEsc(String(k).substring(strlen(k) - 4)) + "\"}";
  }
  j += "],\"posts\":" + String(postsOk) + ",\"last\":\"" + jEsc(lastPostTxt) + "\",\"ago\":" + String(lastPostMs ? (long)((millis() - lastPostMs) / 1000) : -1L) + ",\"m\":\"" + jEsc(hubMsg) + "\"";
  if (hubNets.length()) j += ",\"nets\":" + hubNets;
  if (newSsidSet || newPassSet) j += ",\"pending\":1";
  j += "}";
  hubSta->setValue((uint8_t *)j.c_str(), j.length());
}

static void hubCommand(String c) {
  hubBleSeen = millis();
  int eq = c.indexOf('=');
  String k = eq > 0 ? c.substring(0, eq) : c, v = eq > 0 ? c.substring(eq + 1) : "";
  k.trim();
  if (k == "ssid") { v.trim(); newSsid = v; newSsidSet = true; hubMsg = "WiFi name noted. Tap Save to use it."; }
  else if (k == "pass") { newPass = v; newPassSet = true; hubMsg = "WiFi password noted. Tap Save to use it."; }
  else if (k.length() == 2 && k[0] == 'k' && k[1] >= '1' && k[1] <= '0' + SETUP_HIVES) {
    v.trim(); v.toUpperCase();
    Preferences p; p.begin("hub", false);
    if (v == "-" || !v.length()) { p.remove(k.c_str()); hubMsg = "Hive " + String(k[1]) + " removed from this hub."; }
    else if (v.length() != 16) { hubMsg = "A ThingSpeak Write API Key is 16 letters and numbers. Check it and try again."; p.end(); return; }
    else { p.putString(k.c_str(), v); hubMsg = "Write key for hive " + String(k[1]) + " saved. It is used from the next reading."; }
    p.end();
    settingsLoad();
  }
  else if (k == "scan") {
    hubMsg = "Looking for WiFi networks…"; hubPublish();
    int n = WiFi.scanNetworks(false, false);
    String a = "[";
    for (int i = 0, m = 0; i < n && m < 15; i++) {
      String s = WiFi.SSID(i); if (!s.length() || a.indexOf("\"" + jEsc(s) + "\"") >= 0) continue;
      if (m++) a += ",";
      a += "\"" + jEsc(s) + "\"";
    }
    WiFi.scanDelete();
    hubNets = a + "]";
    hubMsg = n > 0 ? String("Found ") + n + " networks." : "No WiFi networks found.";
  }
  else if (k == "save") {
    if (!newSsidSet && !newPassSet) { hubMsg = "Nothing new to save for the WiFi. Write keys are already saved."; return; }
    Preferences p; p.begin("hub", false);
    if (newSsidSet && newSsid.length()) p.putString("ssid", newSsid);
    if (newPassSet) p.putString("pass", newPass);
    p.end();
    hubMsg = "Saved. The hub is restarting to join the WiFi. Reconnect in a minute to check."; hubPublish();
    delay(1500);
    ESP.restart();
  }
  else hubMsg = "Unknown command: " + k;
}

// Call often from loop() (and from the setup network's loop).
void hubBleTick() {
  static uint32_t lastPub = 0, wifiDownSince = 0;
  HubLine l;
  while (hubBleQ && xQueueReceive(hubBleQ, &l, 0) == pdTRUE) hubCommand(String(l.s));
  bool up = WiFi.status() == WL_CONNECTED;
  if (up) wifiDownSince = 0; else if (!wifiDownSince) wifiDownSince = millis() | 1;
  bool want = hubBleConn || millis() < HUB_BLE_MINUTES * 60000UL || millis() - hubBleSeen < 5 * 60000UL ||
              (wifiDownSince && millis() - wifiDownSince > 60000UL) || !wifiSsid.length();
  hubBleAdvertise(want);
  if (hubBleConn && millis() - lastPub > 500) { lastPub = millis(); hubPublish(); }
}
