// hub_settings.h: the hub's WiFi name, WiFi password and each hive's ThingSpeak Write API Key.
//
// They are kept in the hub's own memory, entered from a phone, so they never go in a file:
//   1. Power the hub up. With nothing saved yet (or if it can't join the WiFi for 2 minutes)
//      it makes its own WiFi network called "SwarmSpy-Hub" (password: swarmspy).
//   2. Join that network from a phone. A setup page opens (or go to http://192.168.4.1).
//   3. Pick the house WiFi, type its password and the Write API Key for each hive. Save.
//      The hub restarts and joins the house WiFi.
// To change them later: hold the BOOT button on the XIAO while plugging the hub in.
//
// If you build it yourself, you can still put them in secrets.h instead (see secrets.example.h);
// anything saved from the phone wins.
#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>

#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef WIFI_SSID
#define WIFI_SSID ""
#endif
#ifndef WIFI_PASS
#define WIFI_PASS ""
#endif

#define PORTAL_SSID     "SwarmSpy-Hub"
#define PORTAL_PASS     "swarmspy"
#define PORTAL_MINUTES  10
#define MAX_HIVE_KEYS   8
#define SETUP_HIVES     4        // how many Write API Key boxes the setup page shows

String wifiSsid, wifiPass;
void (*portalTick)() = nullptr;   // e.g. Bluetooth setup, kept running while the setup network is up
String hiveKey[MAX_HIVE_KEYS + 1];   // [1..8]

static const char *compiledKey(uint8_t n) {
  switch (n) {
#ifdef TS_WRITE_KEY_HIVE1
    case 1: return TS_WRITE_KEY_HIVE1;
#endif
#ifdef TS_WRITE_KEY_HIVE2
    case 2: return TS_WRITE_KEY_HIVE2;
#endif
#ifdef TS_WRITE_KEY_HIVE3
    case 3: return TS_WRITE_KEY_HIVE3;
#endif
#ifdef TS_WRITE_KEY_HIVE4
    case 4: return TS_WRITE_KEY_HIVE4;
#endif
    default: return "";
  }
}

void settingsLoad() {
  Preferences p; p.begin("hub", true);
  wifiSsid = p.getString("ssid", WIFI_SSID);
  wifiPass = p.getString("pass", WIFI_PASS);
  for (uint8_t n = 1; n <= MAX_HIVE_KEYS; n++) hiveKey[n] = p.getString(("k" + String(n)).c_str(), compiledKey(n));
  p.end();
  if (wifiSsid.length() && strcmp(wifiSsid.c_str(), "your-house-wifi") == 0) wifiSsid = "";
}

// That hive's key, or "" if this hub doesn't post for it.
const char *keyFor(uint8_t n) {
  if (n < 1 || n > MAX_HIVE_KEYS) return "";
  const String &k = hiveKey[n];
  if (k.length() < 8 || k.startsWith("XXXX")) return "";
  return k.c_str();
}

// ---------- the setup page ----------
static String htmlEsc(const String &s) {
  String o;
  for (char c : s) { if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;"; else if (c == '&') o += "&amp;"; else if (c == '"') o += "&quot;"; else o += c; }
  return o;
}

static String setupPage(const String &msg) {
  String h = F("<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>Swarm Spy hub</title><style>body{font-family:system-ui,sans-serif;max-width:30em;margin:1em auto;padding:0 1em;background:#fbf6ea;color:#1b140a}"
    "h1{font-size:1.4em}label{display:block;margin:.9em 0 .2em;font-weight:600}input{width:100%;box-sizing:border-box;font-size:1.05em;padding:.5em;border:1px solid #b9a77f;border-radius:8px}"
    "button{margin-top:1.2em;width:100%;font-size:1.1em;padding:.7em;border:0;border-radius:8px;background:#f2b63c;color:#1b140a;font-weight:700}"
    ".n{color:#6b5a3a;font-size:.9em}.m{background:#fff3cf;padding:.6em;border-radius:8px}</style></head><body><h1>Swarm Spy hub setup</h1>");
  if (msg.length()) h += "<p class=m>" + msg + "</p>";
  h += F("<form method=post action=/save><label>House WiFi name</label><input name=ssid list=nets autocomplete=off value='");
  h += htmlEsc(wifiSsid) + "'><datalist id=nets>";
  int n = WiFi.scanComplete();
  for (int i = 0; i < n && i < 20; i++) if (WiFi.SSID(i).length()) h += "<option value=\"" + htmlEsc(WiFi.SSID(i)) + "\">";
  h += F("</datalist><label>WiFi password</label><input name=pass type=password autocomplete=off placeholder='");
  h += wifiPass.length() ? F("saved (leave blank to keep)") : F("password");
  h += "'>";
  for (uint8_t k = 1; k <= SETUP_HIVES; k++) {
    h += "<label>Hive " + String(k) + " ThingSpeak Write API Key</label><input name=k" + String(k) + " autocapitalize=characters autocomplete=off placeholder='";
    h += strlen(keyFor(k)) ? "saved, ends in " + htmlEsc(hiveKey[k].substring(hiveKey[k].length() - 4)) + " (blank = keep)" : String("not used");
    h += "'>";
  }
  h += F("<p class=n>ThingSpeak: open the hive's channel, then API Keys, then copy the <b>Write</b> API Key. "
         "Type a single - in a box to clear it.</p><button>Save and restart</button></form></body></html>");
  return h;
}

// Runs the setup network until saved (restarts) or, if WiFi details exist, until it times out.
void runSetupPortal() {
  Serial.printf("Setup mode: join WiFi '%s' (password %s) and open http://192.168.4.1\n", PORTAL_SSID, PORTAL_PASS);
  WiFi.disconnect(true);
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(PORTAL_SSID, PORTAL_PASS);
  WiFi.scanNetworks(true);
  DNSServer dns; dns.start(53, "*", WiFi.softAPIP());
  WebServer web(80);
  auto page = [&]() { web.send(200, "text/html", setupPage("")); };
  web.on("/", page);
  web.on("/save", HTTP_POST, [&]() {
    Preferences p; p.begin("hub", false);
    String s = web.arg("ssid"); s.trim();
    if (s.length()) p.putString("ssid", s);
    if (web.arg("pass").length()) p.putString("pass", web.arg("pass"));
    for (uint8_t k = 1; k <= SETUP_HIVES; k++) {
      String v = web.arg("k" + String(k)); v.trim(); v.toUpperCase();
      if (v == "-") p.remove(("k" + String(k)).c_str());
      else if (v.length()) p.putString(("k" + String(k)).c_str(), v);
    }
    p.end();
    web.send(200, "text/html", "<!doctype html><meta name=viewport content='width=device-width'><body style='font-family:sans-serif;padding:1em'>"
             "<h2>Saved</h2><p>The hub is restarting and joining your WiFi. You can close this page and rejoin your own WiFi.</p>");
    delay(1500);
    ESP.restart();
  });
  web.onNotFound([&]() { web.sendHeader("Location", "http://192.168.4.1/"); web.send(302, "text/plain", ""); });
  web.begin();
  uint32_t t0 = millis();
  while (!wifiSsid.length() || millis() - t0 < PORTAL_MINUTES * 60000UL) {
    dns.processNextRequest(); web.handleClient();
    if (portalTick) portalTick();
    if (WiFi.scanComplete() == WIFI_SCAN_FAILED) WiFi.scanNetworks(true);
    delay(5);
  }
  Serial.println("Setup mode timed out. Restarting to try the WiFi again.");
  ESP.restart();
}
