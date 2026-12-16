#include "espresense.h"

#include <ArduinoJson.h>

#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "esphome/core/version.h"

#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs.h"

#include "BleFingerprint.h"
#include "BleFingerprintCollection.h"
#include "defaults.h"
#include "string_utils.h"
#include "util.h"

namespace esphome::espresense {

static const char *const TAG = "espresense";
static const char *const NVS_NS = "espresense";
// The node's own iBeacon UUID, as ESPresense advertises it (Companion locates nodes by it).
static const char *const NODE_UUID = "e5ca1ade-f007-ba11-0000-000000000000";

// Commands that persist, in the order they replay at boot. NVS keys are at most 15 characters.
static const char *const PERSISTED[] = {
    "ble_allow",   "name",       "max_distance", "absorption",  "tx_ref_rssi",      "rx_offset_rssi",
    "ref_rssi",    "query",      "include",      "exclude",     "known_macs",       "known_irks",
    "known_tile_seeds", "count_ids", "skip_ms",   "skip_distance", "rssi_window_ms", "max_divisor",
    "forget_ms",   "requery_ms", "count_enter",  "count_exit",  "count_ms",
};

static const char *nvs_key(const std::string &command) {
  if (command == "known_tile_seeds")
    return "tile_seeds";
  return command.c_str();
}

static bool delete_config(const std::string &id) {
  if (mqtt::global_mqtt_client == nullptr || !mqtt::global_mqtt_client->is_connected())
    return false;
  return mqtt::global_mqtt_client->publish(CHANNEL "/settings/" + id + "/config", std::string(), 0, true);
}

static std::string fmt_dbm(float v) { return Sprintf("%g", (double) v); }

bool ESPresense::pub_(const std::string &topic, const std::string &payload, bool retain) {
  return mqtt::global_mqtt_client->publish(topic, payload, 0, retain);
}

void ESPresense::set_ble_allow_(const std::string &s) {
  int bad = 0;
  this->filter_ = Ble::AdvFilter::parse(s, &bad);
  this->ble_allow_ = this->filter_.toString();
  ESP_LOGI(TAG, "BLE scan whitelist: %s%s", this->ble_allow_.empty() ? "off (all adverts)" : this->ble_allow_.c_str(),
           bad ? " (some tokens ignored)" : "");
}

void ESPresense::persist_(const std::string &command, const std::string &value) {
  if (!this->persist_enabled_)
    return;
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
    ESP_LOGW(TAG, "NVS open failed; %s not saved", command.c_str());
    return;
  }
  esp_err_t err = value.empty() ? nvs_erase_key(h, nvs_key(command)) : nvs_set_str(h, nvs_key(command), value.c_str());
  if (err == ESP_ERR_NVS_NOT_FOUND)
    err = ESP_OK;
  if (err == ESP_OK)
    err = nvs_commit(h);
  nvs_close(h);
  if (err != ESP_OK)
    ESP_LOGW(TAG, "NVS write of %s failed: %s", command.c_str(), esp_err_to_name(err));
}

// MQTT-set values outlive a reboot (as they do in the firmware); an empty set clears the override
// and the YAML value applies again.
void ESPresense::load_persisted_() {
  if (!this->persist_enabled_)
    return;
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK)
    return;
  for (const char *c : PERSISTED) {
    std::string command = c;
    size_t len = 0;
    if (nvs_get_str(h, nvs_key(command), nullptr, &len) != ESP_OK || len == 0)
      continue;
    std::string value(len, '\0');
    if (nvs_get_str(h, nvs_key(command), value.data(), &len) != ESP_OK)
      continue;
    value.resize(len - 1);
    ESP_LOGD(TAG, "Saved setting %s = %s", c, value.c_str());
    if (command == "ble_allow")
      this->set_ble_allow_(value);
    else if (command == "name")
      this->room_ = value;
    else
      BleFingerprintCollection::Command(command, value);
  }
  nvs_close(h);
}

void ESPresense::setup() {
  this->yaml_room_ = this->room_;
  if (this->room_id_.empty())
    this->room_id_ = slugify(this->room_);

  BleFingerprintCollection::Setup();
  BleFingerprintCollection::onPersist = nullptr;
  BleFingerprintCollection::onDeleteConfig = delete_config;
  if (this->max_fingerprints_ > 0)
    BleFingerprintCollection::maxFingerprints = this->max_fingerprints_;

  // YAML first, then whatever MQTT set since (kept in NVS).
  this->set_ble_allow_(this->yaml_ble_allow_);
  for (auto &kv : this->yaml_settings_) {
    std::string command = kv.first, value = kv.second;
    BleFingerprintCollection::Command(command, value);
  }
  this->load_persisted_();
  BleFingerprintCollection::ApplyConfig();

  this->rooms_topic_ = CHANNEL "/rooms/" + this->room_id_;
  this->status_topic_ = this->rooms_topic_ + "/status";
  this->tele_topic_ = this->rooms_topic_ + "/telemetry";

#ifdef USE_ESPRESENSE_NODE_BEACON
  if (this->beacon_ != nullptr) {
    // ESPresense's node beacon: major/minor from the chip id, measured power = tx_ref_rssi.
    // Runs before the beacon's own setup (BLUETOOTH before AFTER_BLUETOOTH).
    uint32_t id = CHIPID;
    uint16_t major = (id >> 16) & 0xFFFF, minor = id & 0xFFFF;
    this->beacon_->set_major(major);
    this->beacon_->set_minor(minor);
    this->beacon_->set_measured_power(BleFingerprintCollection::txRefRssi);
    this->beacon_alias_id_ = Sprintf("iBeacon:%s-%u-%u", NODE_UUID, (unsigned) major, (unsigned) minor);
  }
#endif

  auto *mqtt = mqtt::global_mqtt_client;
  mqtt->set_last_will(mqtt::MQTTMessage{this->status_topic_, "offline", 0, true});
  mqtt->set_birth_message(mqtt::MQTTMessage{this->status_topic_, "online", 0, true});
  mqtt->subscribe(this->rooms_topic_ + "/+/set", [this](StringRef topic, StringRef payload) {
    this->on_message_(topic.str(), payload.str());
  });
  mqtt->subscribe(CHANNEL "/settings/+/config", [this](StringRef topic, StringRef payload) {
    this->on_message_(topic.str(), payload.str());
  });

  this->tracker_->set_raw_advertisement_callback({this, [](void *self, const ble_device_base::RawAdvertisement &adv) {
                                                    static_cast<ESPresense *>(self)->on_advert(adv);
                                                  }});
}

void ESPresense::on_advert(const ble_device_base::RawAdvertisement &adv) {
  ble_addr_t addr = Ble::addrFromUint64(adv.address, adv.addr_type);
  uint8_t len = adv.data_len > 255 ? 255 : (uint8_t) adv.data_len;
  // Bluedroid hands over advert and scan response merged, without the PDU type; 0 = ADV_IND.
  Ble::Advert advert(addr, adv.rssi, 0, adv.data, len);
  if (!advert.passes(this->filter_)) {
    this->pf_drop_++;
    return;
  }
  this->pf_pass_++;
  BleFingerprintCollection::Seen(&advert);
}

void ESPresense::on_message_(const std::string &top, std::string pay) {
  auto set_pos = top.rfind("/set");
  auto config_pos = top.rfind("/config");
  if (config_pos != std::string::npos && config_pos > 1 && top.compare(0, 20, CHANNEL "/settings/") == 0) {
    auto id_pos = top.rfind('/', config_pos - 1);
    if (id_pos == std::string::npos)
      return;
    auto id = top.substr(id_pos + 1, config_pos - id_pos - 1);
    ESP_LOGD(TAG, "Config | %s to %s", id.c_str(), pay.c_str());
    BleFingerprintCollection::Config(id, pay);
    return;
  }
  if (set_pos == std::string::npos || set_pos <= 1)
    return;
  auto command_pos = top.rfind('/', set_pos - 1);
  if (command_pos == std::string::npos)
    return;
  auto command = top.substr(command_pos + 1, set_pos - command_pos - 1);
  ESP_LOGD(TAG, "Set    | %s to %s", command.c_str(), pay.c_str());

  if (command == "restart" || command == "reboot") {
    App.safe_reboot();
    return;
  }
  if (command == "wifi_tx_power") {
    ESP_LOGW(TAG, "wifi_tx_power is set by wifi: output_power in the YAML here (re-flash to change)");
    this->online_ = false;  // republish the readback with the real value
    return;
  }

  // An empty payload resets to the YAML value (the firmware resets to its built-in default).
  bool reset = pay.empty();
  std::string stored = command == "rx_adj_rssi" ? "rx_offset_rssi" : command;
  if (reset) {
    auto it = this->yaml_settings_.find(stored);
    if (it != this->yaml_settings_.end())
      pay = it->second;
  }

  bool changed = false;
  if (command == "ble_allow") {
    this->set_ble_allow_(pay.empty() ? this->yaml_ble_allow_ : pay);
    changed = true;
  } else if (command == "name") {
    this->room_ = pay.empty() ? this->yaml_room_ : pay;
    changed = true;
  } else if (BleFingerprintCollection::Command(command, pay)) {
    changed = true;
    if (command == "known_irks" || command == "known_tile_seeds")
      ESP_LOGI(TAG, "%s saved; restart to apply", command.c_str());
  }
  if (!changed)
    return;

  std::string value = reset ? "" : pay;
  if (command == "rx_adj_rssi" && !reset)
    value = toStr(BleFingerprintCollection::rxOffsetRssi);
  this->persist_(stored, value);
  this->online_ = false;
}

bool ESPresense::publish_online_() {
  using namespace BleFingerprintCollection;
  int8_t txq = 0;
  float tx = esp_wifi_get_max_tx_power(&txq) == ESP_OK ? txq / 4.0f : 0;
  bool ok = this->pub_(this->status_topic_, "online", true) && this->pub_(this->rooms_topic_ + "/name", this->room_, true) &&
            this->pub_(this->rooms_topic_ + "/max_distance", toStr(maxDistance), true) &&
            this->pub_(this->rooms_topic_ + "/absorption", toStr(absorption), true) &&
            this->pub_(this->rooms_topic_ + "/tx_ref_rssi", toStr((int) txRefRssi), true) &&
            this->pub_(this->rooms_topic_ + "/rx_offset_rssi", toStr((int) rxOffsetRssi), true) &&
            // Clears the retained rx_adj_rssi that firmware before rx_offset_rssi published.
            this->pub_(this->rooms_topic_ + "/rx_adj_rssi", "", true) &&
            this->pub_(this->rooms_topic_ + "/query", query, true) &&
            this->pub_(this->rooms_topic_ + "/include", include, true) &&
            this->pub_(this->rooms_topic_ + "/exclude", exclude, true) &&
            this->pub_(this->rooms_topic_ + "/known_macs", knownMacs, true) &&
            this->pub_(this->rooms_topic_ + "/known_irks", knownIrks, true) &&
            this->pub_(this->rooms_topic_ + "/count_ids", countIds, true) &&
            this->pub_(this->rooms_topic_ + "/ble_allow", this->ble_allow_.empty() ? "all" : this->ble_allow_, true) &&
            this->pub_(this->rooms_topic_ + "/wifi_tx_power", fmt_dbm(tx), true);
  if (ok && !this->beacon_alias_id_.empty()) {
    JsonDocument json;
    json["id"] = "node:" + this->room_id_;
    json["name"] = this->room_;
    std::string s;
    serializeJson(json, s);
    ok = this->pub_(CHANNEL "/settings/" + this->beacon_alias_id_ + "/config", s, true);
  }
  return ok;
}

bool ESPresense::send_telemetry_(unsigned count, size_t fingerprints) {
  uint32_t now = millis();
  if (now - this->last_tele_ < this->telemetry_interval_)
    return false;
  this->last_tele_ = now;

  JsonDocument doc;
  esp_netif_ip_info_t ip;
  esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  if (netif != nullptr && esp_netif_get_ip_info(netif, &ip) == ESP_OK) {
    char buf[16];
    snprintf(buf, sizeof(buf), IPSTR, IP2STR(&ip.ip));
    doc["ip"] = buf;
  }
  doc["uptime"] = esp_timer_get_time() / 1000000;
  static const char *const reasons[] = {"unknown", "poweron", "ext", "sw", "panic", "int_wdt", "task_wdt", "wdt",
                                        "deepsleep", "brownout", "sdio", "usb", "jtag", "efuse", "pwr_glitch",
                                        "cpu_lockup"};
  unsigned rr = (unsigned) esp_reset_reason();
  doc["reset"] = rr < sizeof(reasons) / sizeof(reasons[0]) ? reasons[rr] : "unknown";
  doc["firm"] = "esphome";
  wifi_ap_record_t ap;
  if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK)
    doc["rssi"] = ap.rssi;
  int8_t txq = 0;
  if (esp_wifi_get_max_tx_power(&txq) == ESP_OK)
    doc["txPwr"] = txq / 4.0f;
  doc["ver"] = std::string("esphome-") + ESPHOME_VERSION;
  if (!BleFingerprintCollection::countIds.empty())
    doc["count"] = count;
  if (this->total_seen_ > 0)
    doc["adverts"] = this->total_seen_;
  if (this->total_fp_seen_ > 0)
    doc["seen"] = this->total_fp_seen_;
  if (this->total_fp_reported_ > 0)
    doc["reported"] = this->total_fp_reported_;
  if (this->report_failed_ > 0)
    doc["failed"] = this->report_failed_;
  if (this->tele_fails_ > 0)
    doc["teleFails"] = this->tele_fails_;
  doc["freeHeap"] = freeHeap();
  doc["maxHeap"] = maxAllocHeap();
  doc["fingerprints"] = fingerprints;
  doc["pfPass"] = this->pf_pass_;
  doc["pfDrop"] = this->pf_drop_;

  std::string s;
  serializeJson(doc, s);
  if (this->pub_(this->tele_topic_, s, false))
    return true;
  this->tele_fails_++;
  return false;
}

void ESPresense::report_loop_() {
  auto fingerprint_count = BleFingerprintCollection::Size();

  unsigned count = 0;
  size_t cursor = 0;
  while (auto lease = BleFingerprintCollection::AcquireNext(cursor, false)) {
    if (lease.fingerprint->shouldCount())
      count++;
    BleFingerprintCollection::Release(lease);
  }

  this->send_telemetry_(count, fingerprint_count);

  cursor = 0;
  while (auto lease = BleFingerprintCollection::AcquireNext(cursor, false)) {
    auto *f = lease.fingerprint;
    auto seen = f->getSeenCount();
    if (seen) {
      this->total_seen_ += seen;
      this->total_fp_seen_++;
    }
    JsonDocument doc;
    JsonObject obj = doc.to<JsonObject>();
    if (f->report(&obj)) {
      std::string s;
      serializeJson(doc, s);
      if (this->pub_(CHANNEL "/devices/" + f->getId() + "/" + this->room_id_, s, false))
        this->total_fp_reported_++;
      else
        this->report_failed_++;
    }
    BleFingerprintCollection::Release(lease);
  }
}

void ESPresense::loop() {
  bool connected = mqtt::global_mqtt_client->is_connected();
  if (!connected) {
    this->online_ = false;
    this->was_connected_ = false;
    return;
  }
  this->was_connected_ = true;
  if (!this->online_)
    this->online_ = this->publish_online_();
  this->report_loop_();
}

void ESPresense::dump_config() {
  ESP_LOGCONFIG(TAG,
                "ESPresense:\n"
                "  Room: %s (id %s)\n"
                "  BLE allow: %s\n"
                "  Max distance: %.1f m, absorption %.2f, tx_ref_rssi %d, rx_offset_rssi %d\n"
                "  Max fingerprints: %d, settings persist: %s",
                this->room_.c_str(), this->room_id_.c_str(), this->ble_allow_.empty() ? "all" : this->ble_allow_.c_str(),
                BleFingerprintCollection::maxDistance, BleFingerprintCollection::absorption,
                (int) BleFingerprintCollection::txRefRssi, (int) BleFingerprintCollection::rxOffsetRssi,
                BleFingerprintCollection::maxFingerprints, YESNO(this->persist_enabled_));
  if (!this->beacon_alias_id_.empty())
    ESP_LOGCONFIG(TAG, "  Node beacon: %s", this->beacon_alias_id_.c_str());
}

}  // namespace esphome::espresense
