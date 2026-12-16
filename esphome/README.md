# ESPresense as an ESPHome component

`components/espresense` runs ESPresense's room-presence code inside an ESPHome node: BLE
fingerprinting, the RSSI filter and distance maths, the Tile resolver, IRK resolution and the
`ble_allow` scan whitelist (txpf). It publishes the same MQTT topics as the firmware, so ESPresense
Companion and Home Assistant's `mqtt_room` see it as one more ESPresense node. ESPHome does Wi-Fi,
OTA, the native API and the MQTT connection, and the node can carry any other ESPHome component
(touch pads, sensors, relays).

Needs ESPHome 2026.12 or newer, `esp32_ble_tracker` and `mqtt`. Built and tested on a classic ESP32
with the esp-idf framework.

## Use

```yaml
external_components:
  - source:
      type: git
      url: https://github.com/bigfoot1970/espresense
      ref: esphome-component
      path: esphome/components
    components: [espresense]

esp32_ble_tracker:
  scan_parameters:
    active: false     # ESPresense scans passively
    interval: 80ms
    window: 60ms
    continuous: true

esp32_ble_beacon:     # optional: the node's own iBeacon, as the firmware sends it
  id: node_beacon
  type: iBeacon
  uuid: e5ca1ade-f007-ba11-0000-000000000000

espresense:
  room: Office
  node_beacon: node_beacon
  ble_allow: tile ibeacon
  known_tile_seeds: !secret tile_seeds
```

Full examples: `examples/espresense-node.yaml` (a plain room node) and `examples/touchpad.yaml`
(the Touchpad board: six touch pads and the Bedroom Touch event next to ESPresense).

## Settings

| YAML | MQTT `rooms/<id>/<command>/set` | Default |
|---|---|---|
| `room` | `name` | the ESPHome node name |
| `room_id` | (topic id, fixed) | `room`, slugified |
| `ble_allow` | `ble_allow` | `tile ibeacon` |
| `max_distance` | `max_distance` | 16 |
| `absorption` | `absorption` | 2.7 |
| `tx_ref_rssi` | `tx_ref_rssi` | -59 |
| `rx_ref_rssi` | `ref_rssi` | -65 |
| `rx_offset_rssi` | `rx_offset_rssi` (and the old `rx_adj_rssi`) | 0 |
| `include`, `exclude`, `known_macs`, `count_ids` | same | empty |
| `known_irks`, `known_tile_seeds` | same (applied at the next restart) | empty |
| `skip_ms`, `skip_distance`, `rssi_window_ms`, `max_divisor`, `forget_ms`, `count_enter`, `count_exit`, `count_ms` | same | firmware defaults |
| `max_fingerprints` | | 45 |
| `telemetry_interval` | | 15 s |
| `persist` | | true |

A value set over MQTT is kept in NVS and survives a reboot, as in the firmware. An empty payload
clears it and the YAML value applies again. `restart` (or `reboot`) restarts the node.
`espresense/settings/<id>/config` (device aliases, names, `rssi@1m`) works as in the firmware.

Topics: `espresense/rooms/<id>/status` (online/offline, as the MQTT birth and will),
`/telemetry` every 15 s, the retained setting readbacks, and `espresense/devices/<device>/<id>`.

## Differences from the ESPresense firmware

- No web UI, captive portal or settings pages: settings come from YAML and MQTT.
- No enrollment (Enroll button, IRK capture); add IRKs with `known_irks`.
- No GATT queries (Mi Flora, name/model lookups); `query` is accepted and ignored.
- No ESPresense HA discovery entities (Restart, Max Distance, Uptime, Free Mem, Count); expose what
  you need through ESPHome's API instead.
- Wi-Fi TX power is ESPHome's `wifi: output_power:`, fixed at build time. `wifi_tx_power/set` is
  ignored; the readback shows the driver's value.
- Updates go through ESPHome OTA, not `update/set`. Telemetry keeps the main fields (ip, uptime,
  reset, rssi, txPwr, adverts, seen, reported, freeHeap, maxHeap, fingerprints, pfPass, pfDrop);
  `ver` reads `esphome-<version>`.
- The firmware's MQTT/telemetry/heap watchdog restarts are gone; ESPHome's own reboot timeouts
  apply. The stuck-BLE-controller restart is kept.
- ESPHome uses Bluedroid, which needs more RAM than ESPresense's NimBLE.
- It takes the tracker's raw advertisement stream, so it can't share a node with `bluetooth_proxy`.
- A node moving from the ESPresense firmware to ESPHome needs one USB flash (the partition tables
  differ).

## Tests

`test/run.sh` builds host checks for the port's own code (address conversion, the whitelist on raw
adverts, the uuid shim, the Tile HMAC against OpenSSL) and runs an iBeacon through the fingerprint
pipeline to its report JSON. It needs g++, OpenSSL headers and ArduinoJson 7:

```sh
ARDUINOJSON=/path/to/ArduinoJson/src esphome/test/run.sh
```
