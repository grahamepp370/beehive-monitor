// config.h: settings for the hub (XIAO ESP32-C6 in its 120 V box, or any XIAO ESP32 on a USB charger).
// Your WiFi name, WiFi password and each hive's ThingSpeak Write API Key are NOT in here:
// you type them on a phone the first time the hub starts (see hub_settings.h).
#pragma once

// Must match NET_ID in the node's config.h.
#define NET_ID             0x5EED2026UL

// How often the hive node takes readings, in minutes. The hub hands these to the node every
// time it answers, so you can change them here and reflash only the hub (the one indoors).
// The node picks up the new times after its next reading. 0 = use the node's own config.h.
#define TEMP_MINUTES       30
#define WEIGHT_MINUTES     60

// Hives: the hub posts for every hive number that has a Write API Key saved (hub's setup
// page, up to 4 there; or secrets.h). Hive names come from the node (set in the app).

// Where readings go. Default: ThingSpeak (each hive's Write API Key from the setup page).
// For your own server (e.g. a Raspberry Pi), uncomment these two lines; the hive keys from the
// setup page are then sent as "Authorization: Bearer <key>". See backend_http_json.h.
// #define BACKEND_HTTP_JSON
// #define BACKEND_URL "http://raspberrypi.local:8080/api/readings"
// Outdoor temperature: a DS18B20 poking out of the bottom of the hub box (cable gland).
// Data to D4 with a 4.7 kΩ pull-up to 3V3. Its reading is sent with every hive's readings.
// Set to 0 if no probe is fitted. Needs the OneWire and DallasTemperature libraries.
#define USE_OUTDOOR_PROBE  1
#define PIN_OUTDOOR        D4

// XIAO ESP32-C6 antenna: 1 = external antenna on the u.FL socket (the 120 V hub box has one,
// through an SMA bulkhead), 0 = the small built-in ceramic antenna.
#define USE_EXTERNAL_ANTENNA 1

// Readings waiting for WiFi or ThingSpeak are kept here (lost if the hub is unplugged).
#define QUEUE_MAX          96

// The XIAO's BOOT button. Hold it while plugging the hub in to open the WiFi / Write key
// setup page again. (GPIO 9 on the XIAO C6 and C3; use 0 on a XIAO S3.)
#define SETUP_PIN            9
