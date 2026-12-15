# Battery life on one 18650, Saskatchewan edition

## The real-world answer: about 1 year per charge. Charge it every fall.

The table further down is the "everything goes to plan" number (1.8 years at the default
30 min / 60 min). For a box **bolted to the outside of the hive and wrapped under the winter
cover in Saskatchewan**, plan on:

| | Per day | One charge lasts |
|---|---|---|
| **Realistic** (radio on longer than the data sheet says, a few resends, sleep 30 µA) | about 4 mAh | **about 12 to 14 months** |
| Pessimistic (weak hub signal, many resends, sleep 50 µA, lots of Bluetooth visits) | about 6 mAh | about 9 months |

**Charge the 18650 to full every fall (late September or October), indoors.** A full charge
then carries it through the whole winter with lots to spare: November to March uses only about
600 mAh, roughly a quarter of the cell, and the cold never gets near the bottom of the battery.
Leaving it two winters on one charge is what gets you into trouble: by the second winter it's
about half empty, and a half-empty cell at −30 °C sags below the 3.4 V cut-off on every radio burst.

**What the winter wrap does for you:** against the hive body and under the cover, the box sits
roughly 10 to 20 °C warmer than the open air (the colony's heat leaks out through the walls). So in
a −40 °C snap the cell sees more like −20 to −30 °C, and on an ordinary −15 °C day it's near
−5 °C. That's the difference between "low battery" warnings in every cold snap and none.

Two things to watch with the wrap:
- **Foil-faced covers block the radio.** Some winter wraps have a reflective foil or metal layer.
  The node's external antenna must poke **out through the wrap**, not sit under it.
  Plain foam or tar-paper wraps only cost a little signal.
- **Moisture.** Condensation collects under wraps. Keep the cable glands tight and the drip loops
  pointing down, and put a small silica-gel pack in the box.

These numbers are estimates from data sheets and experience with similar nodes, not
measurements of this one. Measuring the real sleep current once (see the end of this page)
firms them up, and the app's battery plot will tell you the truth after a month.

## The data-sheet numbers

The short version: **the 18650's own slow self-drain and the winter cold cost more than taking
readings does.** How often the node samples matters, but less than you'd think.

| Temperature / weight every | Node uses per day | Per day, everything included | Estimated life | 6 h plot shows |
|---|---|---|---|---|
| 60 min / 4 h | 0.32 mAh | 2.4 mAh | **about 2 years** (790 days) | 6 temps, 1 or 2 weights |
| 60 min / 60 min | 0.65 mAh | 2.7 mAh | about 1.9 years (700 days) | 6 temps, 6 weights |
| **30 min / 60 min (default)** | 0.86 mAh | 2.9 mAh | **about 1.8 years** (650 days) | 12 temps, 6 weights |
| 15 min / 60 min | 1.3 mAh | 3.4 mAh | about 1.5 years (560 days) | 24 temps, 6 weights |
| 10 min / 30 min | 2.2 mAh | 4.2 mAh | about 1.2 years (450 days) | 36 temps, 12 weights |

"Everything included" adds 0.48 mAh a day of deep sleep, 1.5 mAh a day of self-discharge, and
0.1 mAh a day for Bluetooth setup visits and for the node searching for the hub when it's unplugged.

**Recommendation: 30 min / 60 min.** The 6 h and 12 h plots have enough points to be worth
looking at, a swarm shows up within the hour, and it still gets about a year and a half on a
charge. Make a habit of charging the cell **every fall before the cold sets in**, so it never
goes into a winter half empty. To change the rates, edit `TEMP_MINUTES` and `WEIGHT_MINUTES` in
`firmware/hive_hub/config.h` and reflash the hub only.

## What went into it

| | |
|---|---|
| Cell | a good 3000 mAh 18650 (Samsung 30Q, LG HG2, Molicel P30B). Usable down to the node's 3.4 V cut-off: about 85% = 2550 mAh. |
| Winter | Nov to Mar, box at −15 °C on average and down to −40 °C in cold snaps. A Li-ion cell doesn't *lose* charge in the cold, but its voltage sags and it reaches the cut-off sooner. Budgeting about 25% of the capacity as "can't use it in a cold snap" leaves **about 1900 mAh** to plan on. |
| Self-discharge | about 1.5% a month averaged over the year (less in the cold, more in summer heat): 1.5 mAh a day. This is the single biggest cost. |
| Deep sleep | about 20 µA: XIAO ESP32-C6 15 µA, battery divider 2 µA, probes 1.5 µA, HX711 switched off <1 µA. |
| Temperature reading | about 0.8 s awake at about 40 mA: 0.009 mAh |
| Weight reading (extra) | about 1.8 s at about 35 mA with 1000 Ω load cells: 0.018 mAh (0.03 with 350 Ω cells) |
| Bluetooth setup visit | about 5 min at about 40 mA: about 3 mAh each. A few visits a month is nothing. |

## Saskatchewan-specific things to know

- **Don't charge the cell below 0 °C.** Charging Li-ion in the cold damages it. Bring the node
  (or the cell) inside to charge.
- **Cold snaps can trigger "battery low" early.** At −30 °C or colder the voltage can dip below
  3.4 V while there's still plenty of charge. The node then stops weighing and reads every
  3 hours until it warms up again. That protects the cell and does no harm, but the app will
  show the low-battery banner.
- **Keep the box warm and out of the wind.** Mount it against the hive body, inside the winter
  wrap if you use one. A few degrees warmer makes a real difference.
- **Pick a cell rated for cold discharge.** The cells named above are fine to −20 °C and keep
  working colder at the tiny currents this node draws.
- **Signal in winter:** snow and frost on the box and hive cut the 2.4 GHz range a bit. If the
  Battery card's "Signal at hub" is near −90 dBm in summer, fit the external antenna before
  winter.

## Low battery behaviour (built into the firmware)

| Battery | What the node does |
|---|---|
| above 3.40 V | normal |
| below 3.40 V | stops weighing, temperature every 3 hours, app shows a red "battery low" banner |
| below 3.15 V | one reading a day until it's charged |

## Measuring the sleep current (optional, 10 minutes)

Put a multimeter on its mA (or µA) range in series with the battery's + wire, after the node has
gone to sleep (press RESET with no USB plugged in, wait 6 minutes for Bluetooth setup to time out,
or tap "Done: back to sleep" in the app). Expect 15 to 30 µA. If it's 50 µA, take about 15% off
the lives above. Anything over 100 µA means something is staying powered (usually the HX711).
