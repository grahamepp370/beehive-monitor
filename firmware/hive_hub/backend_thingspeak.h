// backend_thingspeak.h: post a reading to ThingSpeak (one channel per hive).
//   field1 probe 1 °C · field2 probe 2 °C · field3 weight kg · field4 battery V
//   field5 battery % · field6 signal dBm · field7 outdoor °C (hub probe; tick field 7 on the channel)
//   status: n=<hive name>;p1=<probe 1>;p2=<probe 2>;fw=<firmware>;ti=<temp min>;wi=<weight min>[;lb=1][;nc=1]
#pragma once
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include "backend.h"

#define BACKEND_NAME   "ThingSpeak"
#define BACKEND_GAP_MS 16000        // free plan: one update every 15 s

static String tsEnc(const String &s) {
  String o; char b[4];
  for (char c : s) { if (isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.') o += c; else { snprintf(b, sizeof b, "%%%02X", (uint8_t)c); o += b; } }
  return o;
}

bool backendPost(const Upload &u) {
  String q = "https://api.thingspeak.com/update?api_key=" + String(u.token);
  if (u.hasT1) q += "&field1=" + String(u.t1, 2);
  if (u.hasT2) q += "&field2=" + String(u.t2, 2);
  if (u.hasKg) q += "&field3=" + String(u.kg, 2);
  if (u.hasBatt) { q += "&field4=" + String(u.volts, 2); q += "&field5=" + String(u.pct); }
  if (u.hasRssi) q += "&field6=" + String(u.rssi);
  if (u.hasOut) q += "&field7=" + String(u.outdoor, 2);
  String st = "n=" + u.name + ";p1=" + u.p1 + ";p2=" + u.p2 + ";fw=" + u.fw + ";ti=" + u.tempMin + ";wi=" + u.weightMin;
  if (u.lowBatt) st += ";lb=1";
  if (u.noCal) st += ";nc=1";
  q += "&status=" + tsEnc(st);
  if (u.when.length()) q += "&created_at=" + u.when;

  WiFiClientSecure tls; tls.setInsecure();          // ThingSpeak's certificate changes; the key is write-only anyway
  HTTPClient http; http.setTimeout(8000);
  if (!http.begin(tls, q)) return false;
  int code = http.GET();
  String body = code > 0 ? http.getString() : "";
  http.end(); body.trim();
  Serial.printf("ThingSpeak hive %u #%u: HTTP %d, entry %s\n", u.hive, u.seq, code, body.c_str());
  if (code == 400 || code == 401) Serial.println("ThingSpeak refused the Write API Key. Check the hub setup page (hold BOOT while plugging in).");
  return code == 200 && body != "0";                // "0" = refused (too soon, or bad data)
}
