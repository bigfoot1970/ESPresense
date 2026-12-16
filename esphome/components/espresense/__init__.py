"""ESPresense as an ESPHome external component.

Scans BLE through esp32_ble_tracker (raw advertisements), fingerprints and ranges devices with the
ESPresense code, and publishes the ESPresense MQTT topics through ESPHome's mqtt client.
"""

import esphome.codegen as cg
from esphome.components import esp32_ble_tracker
import esphome.config_validation as cv
from esphome.const import CONF_ID
import esphome.final_validate as fv

CODEOWNERS = ["@bigfoot1970"]
DEPENDENCIES = ["esp32", "esp32_ble_tracker", "mqtt"]
AUTO_LOAD = ["json"]
CONFLICTS_WITH = ["bluetooth_proxy"]  # both take the tracker's one raw-advertisement slot

CONF_ROOM = "room"
CONF_ROOM_ID = "room_id"
CONF_BLE_ALLOW = "ble_allow"
CONF_NODE_BEACON = "node_beacon"
CONF_MAX_FINGERPRINTS = "max_fingerprints"
CONF_TELEMETRY_INTERVAL = "telemetry_interval"
CONF_PERSIST = "persist"

NODE_UUID = "e5ca1ade-f007-ba11-0000-000000000000"

espresense_ns = cg.esphome_ns.namespace("espresense")
ESPresense = espresense_ns.class_("ESPresense", cg.Component)


def _str_list(value):
    """A list of strings or one space-separated string, given to the firmware as one string."""
    if isinstance(value, list):
        return " ".join(cv.string_strict(v) for v in value)
    return cv.string(value)


# YAML key -> (ESPresense MQTT set command, validator). Each value is applied at boot exactly as an
# MQTT rooms/<id>/<command>/set with that payload would be.
SETTINGS = {
    "max_distance": ("max_distance", cv.float_range(min=0)),
    "absorption": ("absorption", cv.float_range(min=0)),
    "tx_ref_rssi": ("tx_ref_rssi", cv.int_range(min=-100, max=0)),
    "rx_ref_rssi": ("ref_rssi", cv.int_range(min=-100, max=100)),
    "rx_offset_rssi": ("rx_offset_rssi", cv.int_range(min=-100, max=100)),
    "query": ("query", _str_list),
    "include": ("include", _str_list),
    "exclude": ("exclude", _str_list),
    "known_macs": ("known_macs", _str_list),
    "known_irks": ("known_irks", _str_list),
    "known_tile_seeds": ("known_tile_seeds", _str_list),
    "count_ids": ("count_ids", _str_list),
    "skip_ms": ("skip_ms", cv.positive_int),
    "skip_distance": ("skip_distance", cv.float_range(min=0)),
    "rssi_window_ms": ("rssi_window_ms", cv.int_range(min=100, max=60000)),
    "max_divisor": ("max_divisor", cv.int_range(min=1, max=127)),
    "forget_ms": ("forget_ms", cv.positive_int),
    "requery_ms": ("requery_ms", cv.positive_int),
    "count_enter": ("count_enter", cv.float_range(min=0)),
    "count_exit": ("count_exit", cv.float_range(min=0)),
    "count_ms": ("count_ms", cv.positive_int),
}


def _ble_allow(value):
    return _str_list(value).strip() or "all"


CONFIG_SCHEMA = cv.All(cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(ESPresense),
        cv.GenerateID(esp32_ble_tracker.CONF_ESP32_BLE_ID): cv.use_id(
            esp32_ble_tracker.ESP32BLETracker
        ),
        cv.Optional(CONF_ROOM): cv.string_strict,
        cv.Optional(CONF_ROOM_ID): cv.string_strict,
        # The ESPresense txpf scan whitelist: tile, ibeacon, uuid:<16/128-bit>, mfg:<id>, all.
        cv.Optional(CONF_BLE_ALLOW, default="tile ibeacon"): _ble_allow,
        cv.Optional(CONF_NODE_BEACON): cv.use_id(cg.Component),
        cv.Optional(CONF_MAX_FINGERPRINTS): cv.int_range(min=4, max=200),
        cv.Optional(
            CONF_TELEMETRY_INTERVAL, default="15s"
        ): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_PERSIST, default=True): cv.boolean,
        **{cv.Optional(k): v for k, (_, v) in SETTINGS.items()},
    }
).extend(cv.COMPONENT_SCHEMA),
    # The raw advertisement hook (ble_device_base) and ESP-IDF 6 builds.
    cv.require_esphome_version(2026, 12, 0),
)


def _final_validate(config):
    full = fv.full_config.get()
    if CONF_NODE_BEACON in config:
        beacon_id = config[CONF_NODE_BEACON]
        beacons = full.get("esp32_ble_beacon") or []
        if isinstance(beacons, dict):
            beacons = [beacons]
        match = [b for b in beacons if b.get(CONF_ID) == beacon_id]
        if not match:
            raise cv.Invalid(
                f"node_beacon must name an esp32_ble_beacon (no beacon with id {beacon_id})",
                [CONF_NODE_BEACON],
            )
        uuid = str(match[0].get("uuid", "")).lower()
        if uuid != NODE_UUID:
            raise cv.Invalid(
                f"the node beacon's uuid must be {NODE_UUID} (ESPresense's node UUID), not {uuid}",
                [CONF_NODE_BEACON],
            )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    from esphome.core import CORE

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    tracker = await cg.get_variable(config[esp32_ble_tracker.CONF_ESP32_BLE_ID])
    cg.add(var.set_tracker(tracker))

    room = config.get(CONF_ROOM, CORE.name)
    cg.add(var.set_room(room))
    if CONF_ROOM_ID in config:
        cg.add(var.set_room_id(config[CONF_ROOM_ID]))
    cg.add(var.set_ble_allow(config[CONF_BLE_ALLOW]))
    if CONF_MAX_FINGERPRINTS in config:
        cg.add(var.set_max_fingerprints(config[CONF_MAX_FINGERPRINTS]))
    cg.add(var.set_telemetry_interval(config[CONF_TELEMETRY_INTERVAL]))
    cg.add(var.set_persist(config[CONF_PERSIST]))

    for key, (command, _) in SETTINGS.items():
        if key in config:
            value = config[key]
            cg.add(var.add_setting(command, str(value)))

    if CONF_NODE_BEACON in config:
        beacon = await cg.get_variable(config[CONF_NODE_BEACON])
        cg.add_define("USE_ESPRESENSE_NODE_BEACON")
        cg.add(var.set_node_beacon(beacon))

