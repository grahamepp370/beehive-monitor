# Swarm Spy

Temperature and weight of a beehive, on your phone. Inspired by the coop temperature monitor:
ThingSpeak in the middle and an installable web app on GitHub Pages.

```
 at the hive                                 in the house                      anywhere
┌───────────────────────────┐   ESP-NOW   ┌───────────────────────┐  WiFi   ┌────────────┐   ┌──────────────┐
│ XIAO ESP32-C6 + 18650     │ ──────────▶ │ XIAO ESP32 (hub)      │ ──────▶ │ ThingSpeak │ ◀─│  Swarm Spy   │
│ 2 × DS18B20 in the hive   │ ◀────────── │ on a USB charger      │         │  channel   │   │ app (Pages)  │
│ 4 × 100 kg cells → HX711  │  "got it"   └───────────────────────┘         └────────────┘   └──────────────┘
│ deep sleep between reads  │
└───────────────────────────┘
```

- **Node** (`firmware/hive_node`): wakes every 30 minutes, reads both probes and the battery;
  every hour also weighs the hive. A Setup button on the box wakes it into Bluetooth setup
  for the app (tare, set the weight in lb, live readings). Sends by ESP-NOW, waits for the hub's "got it", sleeps.
  If the hub doesn't answer, it keeps up to 48 readings and sends them later with their real times.
- **Hub** (`firmware/hive_hub`): on house WiFi, answers the node and posts to ThingSpeak.
  It also tells the node how often to measure, so you change the schedule on the hub (indoors)
  and never have to open up the node.
- **App** (`index.html`, "Swarm Spy"): https://grahamepp370.github.io/beehive-monitor/

**Channel matching is automatic.** ESP-NOW only works when both boards are on the same WiFi
channel, and the hub has to use whatever channel your router picks. The hub tells the node its
channel in every answer; if the router changes channel, the node searches 1 to 13 on its next
wake and finds the hub again. Nothing to set.

More detail: [wiring](docs/wiring.md) · [calibrating the scale](docs/calibration.md) · [battery life](docs/battery.md)

## Parts

| Part | Notes |
|---|---|
| Seeed XIAO ESP32-C6 | the node |
| Seeed XIAO ESP32-C6 + CUI 120 V→12 V supply, DROK buck (3.3 V), fuses, u.FL→SMA antenna, plastic junction box | the hub (see [wiring](docs/wiring.md#hub-plugs-into-120-v)); a plain USB charger also works with `USE_EXTERNAL_ANTENNA 0` |
| 18650 Li-ion cell (protected if possible) + single holder | solder the holder to the BAT+/BAT− pads |
| 2 × DS18B20 waterproof stainless probes | 3 m leads are handy |
| 4 × 100 kg 4-wire load cells + HX711 board | plus a small junction box |
| Resistors: 2 × 1 MΩ, 100 kΩ, 4.7 kΩ, 10 kΩ; one 100 nF capacitor | |
| Waterproof momentary push button | the Setup button on the box |
| Weatherproof box, cable glands | |

## Setting it up

### 1. ThingSpeak channel

1. thingspeak.com > Channels > **New Channel**. Name it after the hive.
2. Tick **fields 1 to 7** and name them: `Probe 1`, `Probe 2`, `Weight`, `Battery V`, `Battery %`, `Signal`, `Outdoor`.
   (Already made the channel with 6 fields? Channel Settings > tick Field 7 > Save.)
   (The app doesn't rely on these names; they're for the ThingSpeak site.)
3. Save. From **API Keys** note the **Channel ID**, the **Write API Key** (goes in the hub only) and a **Read API Key** (goes in the app).

### 2. Put the firmware on the two XIAOs (no Arduino needed)

Ready-made files are in [`firmware/bin`](firmware/bin): `swarm-spy-hub-v1.1.bin` and
`swarm-spy-node-v1.1.bin`. Each one goes on its XIAO ESP32-C6 like this, from a computer with
Chrome or Edge:

1. Plug the XIAO into the computer with a USB-C cable (a data cable, not a charge-only one).
   Do the hub before it goes in its 120 V box: never have USB and mains connected together.
2. Open https://espressif.github.io/esptool-js/ and click **Connect**. Pick the port that
   appears (e.g. "USB JTAG/serial debug unit") and click Connect.
   Nothing shows up? Hold the tiny **B** (BOOT) button on the XIAO, plug it in, then let go.
3. Under **Program**, set **Flash Address** to `0x0` and **Choose File** the `.bin`.
4. Click **Program** and wait for it to finish (about a minute). Unplug and plug it back in.

Optional check: click **Disconnect**, then under **Console** click **Start** and press the XIAO's
**R** (reset) button. You'll see what it's doing.

### 3. Hub: WiFi and the ThingSpeak Write key (from a phone)

1. Power the hub up (USB or its box). The first time, it makes its own WiFi network called
   **SwarmSpy-Hub**. On a phone, join it with the password **swarmspy**.
2. A setup page opens by itself (if not, go to http://192.168.4.1).
3. Pick your house WiFi, type its password, and paste the hive's ThingSpeak **Write API Key**
   (the channel's *API Keys* tab). Tap **Save and restart**. The hub joins the house WiFi.
4. Wire it into its box ([wiring](docs/wiring.md#hub-plugs-into-120-v)) and plug it in where WiFi
   is good, ideally on the bee-yard side of the house.

These are kept inside the hub, never in a file or on GitHub.

**Changing them later without opening the box:** use the app's **Hub Setup** tab over Bluetooth.
The hub's Bluetooth ("SwarmSpy Hub") is on for 15 minutes after it's powered up (switch its
outlet off and on), and also comes on by itself whenever it has lost the WiFi for a minute.
There you can pick the WiFi, change its password, and add or change each hive's Write key.
If the WiFi stays down for 10 minutes, the hub also opens the SwarmSpy-Hub setup network.
(Holding the XIAO's BOOT button while plugging it in still works too.) If the hub can't
join the WiFi for 2 minutes after starting, it opens the setup network by itself for 10 minutes,
then tries the WiFi again.

### Building it yourself (Arduino IDE, optional)

- Boards Manager: **esp32 by Espressif Systems**, version 3.x (the .bin files were built with 3.3.7).
- Library Manager: **OneWire** and **DallasTemperature**. Bluetooth comes with the board package.
- Board: **XIAO_ESP32C6**. **Tools > Partition Scheme: "Huge APP (3MB No OTA)"** for both
  (the node with Bluetooth + WiFi is too big for the default). Leave "USB CDC On Boot" **Enabled**.
- The hub's WiFi and Write key still come from the phone setup page. (Or copy `secrets.example.h`
  to `secrets.h` and fill it in; `secrets.h` is never uploaded to GitHub.)

### 4. Node

1. Wire it up: [docs/wiring.md](docs/wiring.md).
2. Flash `swarm-spy-node-v1.1.bin` (step 2), or upload `firmware/hive_node/hive_node.ino`.
3. Calibrate the scale and check the probes: [docs/calibration.md](docs/calibration.md).
   The `send` command there checks the link to the hub.
4. Within a minute the channel on ThingSpeak gets its first entry (or the hub's serial console
   shows `ThingSpeak hive 1 #1: HTTP 200, entry 1`).

### 5. App

Open https://grahamepp370.github.io/beehive-monitor/ on your phone and go to **Setup**. Press the
Setup button on the hive's box, tap **Connect by Bluetooth**, and fill in **This hive**: its name,
the probe names, and the ThingSpeak Channel ID and Read API Key. These are saved on the hive
node itself, so every phone that connects gets the same names, and the hive appears on your tabs.
(No Bluetooth, e.g. Safari on an iPhone? *Setup > This phone > Add a hive without Bluetooth*
takes the channel ID and Read key by hand; the names still arrive with the data.) On Android, **Install app** puts it on the home screen; on iPhone use
Share > Add to Home Screen.

One tab per hive (named by the hive, set over Bluetooth), then **Setup**:
- **Temperature**: both probes on one plot, with 24 h max / min / average for each underneath
  and the 32 to 36 °C brood range shaded.
- **Weight** (lb, or kg in Hive settings): now, change over the last 24 h, and a warning
  banner for a sudden drop of about 3 lb or more (an inspection, a harvest, or a swarm).
- **Outdoor temperature**: from a probe on the hub box, with 24 h max / min / average.
- **Hive battery**: voltage plot, charge and signal strength at the hub.
- **Setup**: connects to the node over Bluetooth after you press its Setup button: live
  readings; the hive's name, probe names, hive number and ThingSpeak channel; tare, set the
  current weight, first-time calibration; and this phone's lb/kg choice and hive list.

Every plot has 6 h / 12 h / 24 h / custom dates, a touch crosshair, and **Download CSV**.

## Changing how often it measures

Edit `TEMP_MINUTES` and `WEIGHT_MINUTES` in `firmware/hive_hub/config.h` and reflash the
**hub**. The node picks up the new schedule after its next reading. Weight is taken every Nth
temperature reading, so make the weight time a multiple of the temperature time.
See [battery.md](docs/battery.md) for a comparison of rates and battery life in a prairie winter.

## More hives

Each hive gets its own node and its own ThingSpeak channel; one hub serves them all.
Give each node its own hive number (Setup > This hive > Hive number, or `HIVE_NUMBER` in its
`config.h`) and give the hub that hive's Write key on its setup page (hold BOOT while plugging it in).
Each hive gets its own tab in the app.

## Hives for everyone (share the link)

The file `hives.json` in this repo lists the hives that **every phone** sees when it opens
https://grahamepp370.github.io/beehive-monitor/. Nobody has to set anything up on their phone.

To fill it in once your ThingSpeak channel exists:

1. On ThingSpeak, open the hive's channel. Note the **Channel ID** (on the channel page) and
   the **Read API Key** (the *API Keys* tab). Use the READ key only, never the Write key.
2. On GitHub, open `hives.json` in this repo and click the **pencil** icon (Edit this file).
3. Put the numbers between the quotes:
   ```json
   { "id": 1, "name": "Hive 1", "channel": "1234567", "readKey": "ABCDEF1234567890" }
   ```
4. Click **Commit changes** (green button), then **Commit changes** again.
   Phones pick it up in a minute or two (or after a refresh).

For more hives, copy the `{ ... }` block, put a comma between blocks, and change `id`
to match the hive number set on that hive's node. If you later run your own server
(e.g. a Raspberry Pi), use `"url": "https://your-pi/hive1.json"` instead of channel and key.

Hives added on a phone (by Bluetooth or "Add a hive without Bluetooth") still work and
stay on that phone only. Removing a shared hive on a phone just hides it on that phone.
Note: because the repo is public, the Read key in `hives.json` lets anyone read the data
(read only; nobody can change it).

## Moving off ThingSpeak later (e.g. to a Raspberry Pi)

ThingSpeak is only used in two small, swappable places, so nothing else has to change:

- **Hub:** `firmware/hive_hub/backend_thingspeak.h` does the upload. `backend_http_json.h`
  already POSTs the same reading as JSON to any URL (format in that file). To switch, uncomment
  `BACKEND_HTTP_JSON` and `BACKEND_URL` in the hub's `config.h` and reflash the hub only.
- **App:** `SOURCES` in `index.html` reads the data. The `json` source already reads from your
  own server: `GET <url>?hive=N&start=..&end=..` answering a JSON list (format in the code).
  Add the hive under *Setup > This phone > Add a hive without Bluetooth > your own server's URL*.
- **Node:** knows nothing about ThingSpeak (it only talks ESP-NOW to the hub). It just stores the
  channel ID and Read key so phones can find the data.

The Pi side is a small web app with a database (for example Python + SQLite) that stores the
POSTs and answers the GETs. Ask when you get there.

## Troubleshooting

| What you see | Likely cause |
|---|---|
| Node `send` says the hub did not answer on any channel | Hub not powered or not on WiFi yet; `NET_ID` different in the two `config.h` files; no Write key saved on the hub for that hive number. |
| Hub says `ThingSpeak refused the Write API Key` | Wrong Write key: hold BOOT while plugging the hub in and enter it again. |
| App: "ThingSpeak refused the channel ID or Read API Key" | Use the **Read** key; check the channel number. |
| Temperature shows `--` for one probe | Probe unplugged or the 4.7 kΩ pull-up missing. Run `probes`. |
| No weights, banner says not calibrated | Do the calibration. |
| Weight jumps after a snowfall | It's weighing the snow too. Normal. |
| Signal worse than −90 dBm, gaps in the charts | Move the hub closer, or fit an external antenna on the node (see wiring). |

## Files

```
beehive-monitor/
  index.html, sw.js, manifest.webmanifest, icons   the app
  firmware/hive_node/   hive_node.ino, config.h, hive_protocol.h
  firmware/hive_hub/    hive_hub.ino, config.h, hub_settings.h (phone setup page), hive_protocol.h
  firmware/bin/         ready-to-flash .bin files for both
  docs/                 wiring.md, calibration.md, battery.md
```

`hive_protocol.h` is the same file in both firmware folders. Change both together.
