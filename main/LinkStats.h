#pragma once

#include <ArduinoJson.h>

#include <cstdint>

// linkstats: why a node drops off. Counts Wi-Fi disconnects by 802.11/ESP reason code and MQTT
// disconnects (split by whether Wi-Fi was still associated), keeps the last socket error, and
// carries the last causes across a soft reset (RTC no-init RAM) so a watchdog reboot still says
// what came before it. Everything is reported in telemetry, so it shows up as attributes of the
// node's Connectivity entity in Home Assistant.
namespace LinkStats {
void Init();  // once at boot, before Wi-Fi starts
void WifiDisconnected(uint8_t reason, int8_t rssi);
void WifiConnected();
void MqttDisconnected(bool wifiAssociated);
void MqttError(int type, int sockErrno, int tlsErr, int connectRc);
void NoteRestart(const char* why);  // call right before a deliberate esp_restart()
void AddTelemetry(JsonDocument& doc);
}  // namespace LinkStats
