// backend_http_json.h: POST each reading as JSON to a server of your own (e.g. a Raspberry Pi).
// Turn it on in config.h with  #define BACKEND_HTTP_JSON  and set BACKEND_URL there.
//
// Request:  POST BACKEND_URL   Authorization: Bearer <the hive's key from the hub setup page>
//   {"hive":1,"seq":42,"time":"2026-12-09T01:00:00Z","name":"Back fence","p1":"Brood","p2":"Top",
//    "fw":"1.1","t1":34.52,"t2":27.10,"kg":52.31,"volts":3.98,"pct":80,"rssi":-71,"outdoor":-18.25,
//    "temp_min":30,"weight_min":60,"low_batt":false,"no_cal":false}
//   Values the node didn't measure this time are left out. "time" is missing if the hub's
//   clock isn't set yet (then use the time it arrived).
// Any 2xx answer counts as stored; anything else is retried later.
#pragma once
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include "backend.h"

#ifndef BACKEND_URL
#error "Set BACKEND_URL in config.h, e.g. http://raspberrypi.local:8080/api/readings"
#endif
#define BACKEND_NAME   "your server"
#define BACKEND_GAP_MS 1000

static String jStr(const String &s) {
  String o = "\"";
  for (char c : s) { if (c == '"' || c == '\\') o += '\\'; if ((uint8_t)c >= 32) o += c; }
  return o + "\"";
}

bool backendPost(const Upload &u) {
  String j = "{\"hive\":" + String(u.hive) + ",\"seq\":" + String(u.seq);
  if (u.when.length()) j += ",\"time\":" + jStr(u.when);
  j += ",\"name\":" + jStr(u.name) + ",\"p1\":" + jStr(u.p1) + ",\"p2\":" + jStr(u.p2) + ",\"fw\":" + jStr(u.fw);
  if (u.hasT1) j += ",\"t1\":" + String(u.t1, 2);
  if (u.hasT2) j += ",\"t2\":" + String(u.t2, 2);
  if (u.hasKg) j += ",\"kg\":" + String(u.kg, 2);
  if (u.hasBatt) j += ",\"volts\":" + String(u.volts, 2) + ",\"pct\":" + String(u.pct);
  if (u.hasRssi) j += ",\"rssi\":" + String(u.rssi);
  if (u.hasOut) j += ",\"outdoor\":" + String(u.outdoor, 2);
  j += ",\"temp_min\":" + String(u.tempMin) + ",\"weight_min\":" + String(u.weightMin);
  j += String(",\"low_batt\":") + (u.lowBatt ? "true" : "false") + ",\"no_cal\":" + (u.noCal ? "true" : "false") + "}";

  HTTPClient http; http.setTimeout(8000);
  WiFiClientSecure tls; WiFiClient plain;
  bool https = String(BACKEND_URL).startsWith("https");
  if (https) tls.setInsecure();
  if (!(https ? http.begin(tls, BACKEND_URL) : http.begin(plain, BACKEND_URL))) return false;
  http.addHeader("Content-Type", "application/json");
  if (u.token && *u.token) http.addHeader("Authorization", String("Bearer ") + u.token);
  int code = http.POST(j);
  http.end();
  Serial.printf("Server hive %u #%u: HTTP %d\n", u.hive, u.seq, code);
  return code >= 200 && code < 300;
}
