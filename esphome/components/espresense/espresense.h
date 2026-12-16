#pragma once
// ESPresense as an ESPHome component: BLE fingerprinting, distance, Tile resolver, ble_allow packet
// filter and the ESPresense MQTT topics (espresense/rooms/<id>/..., espresense/devices/...), so
// ESPresense Companion and Home Assistant's mqtt_room keep working. ESPHome owns Wi-Fi, OTA, the
// API and the MQTT connection; this component only rides on them.

#include <map>
#include <string>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/components/esp32_ble_tracker/esp32_ble_tracker.h"
#include "esphome/components/mqtt/mqtt_client.h"
#ifdef USE_ESPRESENSE_NODE_BEACON
#include "esphome/components/esp32_ble_beacon/esp32_ble_beacon.h"
#endif

#include "Ble.h"

namespace esphome::espresense {

class ESPresense : public Component {
 public:
  void set_tracker(esp32_ble_tracker::ESP32BLETracker *tracker) { this->tracker_ = tracker; }
  void set_room(const std::string &room) { this->room_ = room; }
  void set_room_id(const std::string &room_id) { this->room_id_ = room_id; }
  void set_ble_allow(const std::string &ble_allow) { this->yaml_ble_allow_ = ble_allow; }
  void set_max_fingerprints(int n) { this->max_fingerprints_ = n; }
  void set_telemetry_interval(uint32_t ms) { this->telemetry_interval_ = ms; }
  void set_persist(bool persist) { this->persist_enabled_ = persist; }
  /// A YAML setting, given as the payload its MQTT set command takes (rooms/<id>/<command>/set).
  void add_setting(const char *command, const std::string &value) { this->yaml_settings_[command] = value; }
#ifdef USE_ESPRESENSE_NODE_BEACON
  void set_node_beacon(esp32_ble_beacon::ESP32BLEBeacon *beacon) { this->beacon_ = beacon; }
#endif

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::BLUETOOTH; }

  void on_advert(const ble_device_base::RawAdvertisement &adv);

 protected:
  void on_message_(const std::string &topic, std::string payload);
  void set_ble_allow_(const std::string &s);
  bool publish_online_();
  bool send_telemetry_(unsigned count, size_t fingerprints);
  void report_loop_();
  void persist_(const std::string &command, const std::string &value);
  void load_persisted_();
  bool pub_(const std::string &topic, const std::string &payload, bool retain);

  esp32_ble_tracker::ESP32BLETracker *tracker_{nullptr};
#ifdef USE_ESPRESENSE_NODE_BEACON
  esp32_ble_beacon::ESP32BLEBeacon *beacon_{nullptr};
#endif
  std::string room_;
  std::string yaml_room_;
  std::string room_id_;
  std::string yaml_ble_allow_;
  std::string ble_allow_;
  std::map<std::string, std::string> yaml_settings_;
  int max_fingerprints_{0};
  uint32_t telemetry_interval_{15000};
  bool persist_enabled_{true};

  std::string rooms_topic_;
  std::string status_topic_;
  std::string tele_topic_;
  std::string beacon_alias_id_;

  Ble::AdvFilter filter_;
  bool online_{false};
  bool was_connected_{false};
  uint32_t last_tele_{0};
  uint32_t pf_pass_{0};
  uint32_t pf_drop_{0};
  uint32_t total_seen_{0};
  uint32_t total_fp_seen_{0};
  uint32_t total_fp_reported_{0};
  uint32_t report_failed_{0};
  uint32_t tele_fails_{0};
};

}  // namespace esphome::espresense
