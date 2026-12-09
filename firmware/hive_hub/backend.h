// backend.h: what the hub sends for one reading, whatever the server is.
// The hub builds an Upload and hands it to backendPost(). Today that's ThingSpeak
// (backend_thingspeak.h); backend_http_json.h POSTs the same reading as JSON to a server
// of your own, such as a Raspberry Pi. Pick one in config.h.
#pragma once
#include <Arduino.h>

struct Upload {
  uint8_t  hive;            // hive number 1..8
  uint16_t seq;             // the node's reading number (for logs / de-duplication)
  const char *token;        // that hive's write key (ThingSpeak Write API Key, or your server's token)
  String   name, p1, p2;    // hive and probe names, as set on the node
  String   fw;              // node firmware, e.g. "1.1"
  String   when;            // when it was measured, ISO 8601 UTC ("2026-12-09T01:00:00Z"); empty = now
  bool     hasT1, hasT2, hasKg, hasBatt, hasRssi, hasOut;
  float    t1, t2;          // °C
  float    kg;              // hive weight
  float    volts;           // battery
  int      pct;             // battery charge estimate, %
  int      rssi;            // signal of the node at the hub, dBm
  float    outdoor;         // outdoor temperature at the hub, °C (hub's own probe)
  uint16_t tempMin, weightMin;   // the node's schedule
  bool     lowBatt, noCal;
};

// true = the server stored it; false = try again later.
bool backendPost(const Upload &u);
