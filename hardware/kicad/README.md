# Hive node KiCad schematic

Open `hive-node.kicad_pro` in KiCad 7 or newer. `hive-node.pdf` is the same sheet for printing.

- The parts (XIAO ESP32-C6, HX711 module, DS18B20 probe, 4-wire load cell, resistor, capacitor, 18650, push button, power symbols) are in the project's own library, `hive_node.kicad_sym`, so nothing else needs installing.
- Connections are made with net labels: every pin with the same label (for example `ONEWIRE` or `HX_SCK`) is on the same wire.
- Pins match `firmware/hive_node/config.h`: D0 battery divider, D1 Setup button, D2 HX711 SCK, D3 HX711 DT, D4 DS18B20 data.
- There are no footprints yet: it is a wiring schematic, not a PCB.
