#pragma once
#include <string>

// Capacitive touch pads (ESP32 classic only): the "touch" setting on the hardware endpoint, a
// JSON list such as
//   [{"name": "Desk Fan", "pin": 4, "threshold": 950},
//    {"name": "Bedroom Touch", "pin": 27, "threshold": 800, "type": "event"}]
// pin: a touch GPIO (4, 0, 2, 15, 13, 12, 14, 27, 33, 32). threshold: touched while the raw
// count is below it (a finger lowers the count). on/off: seconds the pad must read touched /
// untouched before the state changes (defaults 0.1 / 0.05, ESPHome's delayed_on/delayed_off).
// type: "binary" (default) publishes ON/OFF to <room>/touch_<n>, a binary_sensor in Home
// Assistant. "event" publishes {"event_type": "short_touch" | "long_touch"} to <room>/touch_<n>,
// an event entity: short = touched at most "short" s (0.4) then released for "gap" s (0.2),
// long = held "long" s (0.5).
// Every pad also has <room>/touch_<n>_raw (average raw count, every touch_raw_interval s) and
// <room>/touch_<n>_threshold, settable with <room>/touch_<n>_threshold/set (saved).
// Touch is measured like ESPHome's esp32_touch defaults (8.192 ms per pad, 27.3 ms sleep,
// 0.5 V / 2.7 V), so ESPHome thresholds should carry over; check the raw readings.
namespace Touch {
constexpr int MAX = 10;

void ConnectToWifi(bool updating);
void Setup();
void SerialReport();
void Loop();
bool SendDiscovery();
bool SendOnline();
bool Command(const std::string& command, const std::string& pay);
}  // namespace Touch
