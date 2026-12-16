#pragma once
#include <ArduinoJson.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <initializer_list>
#include <string>

#include "rssi.h"

const char* const EC_DIAGNOSTIC = "diagnostic";
const char* const EC_CONFIG = "config";
const char* const EC_NONE = "";

static const char* const DEVICE_CLASS_NONE = "";

namespace Mqtt {
// uri: mqtt:// or mqtts://host[:port]. Over mqtts:// the broker is
// verified against caPem, or against the built-in public CA bundle when it's empty.
void Setup(const std::string& uri, const std::string& user, const std::string& pass,
           const std::string& clientId, const std::string& willTopic, std::string caPem);
bool connected();
// False when there's no client: the server setting couldn't be used, so reconnecting won't help.
bool configured();
void reconnect();
// Least free stack the MQTT task has had, in bytes; 0 before its first event.
UBaseType_t stackLeft();
// After discovery: listen to this node's retained discovery configs for 2 s and delete any
// it didn't just announce (removed inputs/outputs, disabled sensors, pre-v5 entities).
void PruneStaleDiscovery();
}  // namespace Mqtt

bool pub(const char* topic, uint8_t qos, bool retain, const char* payload, size_t length = 0);
bool pub(const char* topic, uint8_t qos, bool retain, JsonVariantConst jsonDoc);
void commonDiscovery();

bool sendConnectivityDiscovery();

bool sendTeleBinarySensorDiscovery(const std::string& name, const std::string& entityCategory, const std::string& temp, const std::string& devClass = DEVICE_CLASS_NONE);
bool sendTeleSensorDiscovery(const std::string& name, const std::string& entityCategory, const std::string& temp, const std::string& devClass = DEVICE_CLASS_NONE, const std::string& units = "");

bool sendBinarySensorDiscovery(const std::string& name, const std::string& entityCategory, const std::string& devClass = DEVICE_CLASS_NONE);
// slug is the state topic (~/<slug>) and unique id suffix; name is only the display name.
bool sendBinarySensorDiscovery(const std::string& slug, const std::string& name, const std::string& entityCategory, const std::string& devClass);
bool sendSensorDiscovery(const std::string& name, const std::string& entityCategory, const std::string& devClass = DEVICE_CLASS_NONE, const std::string& units = "", bool frcUpdate = false);

bool sendButtonDiscovery(const std::string& name, const std::string& entityCategory);
bool sendSwitchDiscovery(const std::string& name, const std::string& entityCategory);
bool sendSwitchDiscovery(const std::string& slug, const std::string& name, const std::string& entityCategory);
bool sendNumberDiscovery(const std::string& name, const std::string& entityCategory);
bool sendNumberDiscovery(const std::string& slug, const std::string& name, const std::string& entityCategory);
bool sendLightDiscovery(const std::string& name, const std::string& entityCategory, bool rgb, bool rgbw);

// Touch pads. slug is the topic (~/<slug>) and unique id suffix; name is only the display name.
// Sensor with a measurement state class (graphs in HA).
bool sendMeasurementSensorDiscovery(const std::string& slug, const std::string& name, const std::string& entityCategory);
// Number with its own range; HA's default 1-100 would clamp touch thresholds.
bool sendNumberDiscovery(const std::string& slug, const std::string& name, const std::string& entityCategory, float min, float max, float step);
// HA event entity: payloads on ~/<slug> are {"event_type": "<one of eventTypes>"}, not retained.
bool sendEventDiscovery(const std::string& slug, const std::string& name, std::initializer_list<const char*> eventTypes, const std::string& devClass);

bool sendDeleteDiscovery(const std::string& domain, const std::string& name);

bool sendConfig(const std::string& id, const std::string& alias, const std::string& name = "", int calRssi = NO_RSSI);
bool deleteConfig(const std::string& id);
