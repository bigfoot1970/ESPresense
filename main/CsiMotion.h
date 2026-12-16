#pragma once
#include <ArduinoJson.h>

#include <string>

// Wi-Fi CSI motion sensing (experimental), from ESPectre's detector. Off by default.
// When on, the node pings its own Wi-Fi gateway at csi_pps (10-100, default 100) and runs
// ESPectre's lightweight detector on the channel state information of the gateway's replies.
// Publishes ~/csi_motion (ON/OFF, retained) and ~/csi_motion_score (0-1).
namespace CsiMotion {
void ConnectToWifi();  // registers settings; starts sensing when enabled
void Loop();           // publishes state changes (loop task)
bool SendDiscovery();
bool SendOnline();     // retained readbacks of the settings
// csi_motion (ON/OFF), csi_pps, csi_min_occ (30-100 % slot fill, default 70), csi_hold (s, 0-600), csi_threshold
// (0 = calibrate), csi_recalibrate.
// Sets *rediscover when the entity set changes (sensing switched on or off).
bool Command(const std::string& command, const std::string& pay, bool* rediscover);
void AddTelemetry(JsonDocument& doc);
// True when the station should associate at 20 MHz (sensing on); Network::connect asks before connecting.
bool WantsHt20();
}  // namespace CsiMotion
