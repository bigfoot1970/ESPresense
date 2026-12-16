#include "Touch.h"

#include <cstring>
#include <vector>

#include "Settings.h"
#include "TouchLogic.h"
#include "defaults.h"
#include "globals.h"
#include "mqtt.h"
#include "string_utils.h"
#include "util.h"

#if CONFIG_IDF_TARGET_ESP32
#include "driver/touch_pad.h"
#define TOUCH_SUPPORTED 1
#else
#define TOUCH_SUPPORTED 0
#endif

#ifndef DEFAULT_TOUCH
#define DEFAULT_TOUCH "[]"
#endif

namespace Touch {
namespace {
constexpr const char* SHORT_EVENT = "short_touch";
constexpr const char* LONG_EVENT = "long_touch";

struct Pad {
    int index = 0;
    std::string name;
    int8_t pin = -1, channel = -1;
    uint16_t threshold = 0;
    bool event = false;
    TouchDebounce debounce;
    TouchClicks clicks;
    int8_t last = -1;  // published binary state: -1 none yet
    uint16_t raw = 0;
    uint32_t rawSum = 0, rawCount = 0;
    bool thresholdDirty = true;

    std::string id() const { return Sprintf("touch_%d", index); }
    std::string topic(const char* suffix = "") const { return roomsTopic + "/" + id() + suffix; }
};

std::vector<Pad> pads;
long rawInterval = 5;
bool started = false;
unsigned long lastRaw = 0;

uint32_t ms(float seconds, float fallback) {
    if (!(seconds >= 0)) seconds = fallback;  // also NaN
    if (seconds > 60) seconds = 60;
    return (uint32_t)(seconds * 1000 + 0.5f);
}

// The stored list (or the build default), with pad n's threshold replaced. Keeps every other key.
bool saveThreshold(int n, uint16_t threshold) {
    std::string text = Settings::slurp("/touch");
    if (text.empty()) text = DEFAULT_TOUCH;
    DynamicJsonDocument list(text.size() * 2 + 512);
    if (deserializeJson(list, text)) return false;
    JsonArray a = list.as<JsonArray>();
    if (n < 1 || n > (int)a.size()) return false;
    a[n - 1]["threshold"] = threshold;
    std::string out;
    serializeJson(list, out);
    return spurt("/touch", out);
}
}  // namespace

void ConnectToWifi(bool updating) {
    pads.clear();
#if TOUCH_SUPPORTED
    std::string text = Settings::json("touch", DEFAULT_TOUCH, "Touch pads", {{"pin", PinUse::Input}});
    rawInterval = Settings::integer("touch_raw_interval", 0, 3600, 5, "Seconds between touch raw readings (0 = off)");
    DynamicJsonDocument list(text.size() * 2 + 512);
    if (deserializeJson(list, text)) {
        Log.println("Touch: invalid JSON, ignored");
        return;
    }
    for (JsonObject o : list.as<JsonArray>()) {
        if ((int)pads.size() >= MAX) break;
        Pad p;
        p.index = pads.size() + 1;
        p.name = o["name"] | "";
        if (p.name.empty()) p.name = Sprintf("Touch %d", p.index);
        p.pin = o["pin"] | -1;
        p.channel = touchChannelForPin(p.pin);
        if (p.channel < 0) p.pin = -1;
        long t = o["threshold"] | 0L;
        p.threshold = t < 0 ? 0 : t > 65535 ? 65535 : (uint16_t)t;
        p.event = strcmp(o["type"] | "binary", "event") == 0;
        p.debounce.onMs = ms(o["on"] | 0.1f, 0.1f);
        p.debounce.offMs = ms(o["off"] | 0.05f, 0.05f);
        p.clicks.shortMaxMs = ms(o["short"] | 0.4f, 0.4f);
        p.clicks.gapMs = ms(o["gap"] | 0.2f, 0.2f);
        p.clicks.longMs = ms(o["long"] | 0.5f, 0.5f);
        if (p.clicks.longMs == 0) p.clicks.longMs = 1;
        p.clicks.cooldownMs = ms(o["cooldown"] | 1.0f, 1.0f);
        pads.push_back(p);
    }
#endif
}

void Setup() {
#if TOUCH_SUPPORTED
    bool any = false;
    for (auto& p : pads) any |= p.pin >= 0;
    if (!any) return;
    // ESPHome esp32_touch defaults: sleep 27306 us (4096 cycles of the 150 kHz RTC clock),
    // measure 8192 us (0xffff cycles of 8 MHz), reference 0.5 V low / 2.7 V high, no attenuation.
    if (touch_pad_init() != ESP_OK) {
        Log.println("Touch: init failed");
        return;
    }
    touch_pad_set_fsm_mode(TOUCH_FSM_MODE_TIMER);
    touch_pad_set_measurement_interval(0x1000);
    touch_pad_set_measurement_clock_cycles(0xffff);
    touch_pad_set_voltage(TOUCH_HVOLT_2V7, TOUCH_LVOLT_0V5, TOUCH_HVOLT_ATTEN_0V);
    for (auto& p : pads)
        if (p.pin >= 0 && touch_pad_config((touch_pad_t)p.channel, 0) != ESP_OK) {
            Log.printf("Touch %d: pin %d config failed\n", p.index, p.pin);
            p.pin = -1;
        }
    started = true;
#endif
}

void SerialReport() {
    for (auto& p : pads) {
        Log.printf("Touch %d:      ", p.index);
        if (p.pin < 0)
            Log.println("disabled (not a touch pin)");
        else
            Log.printf("%s, pin %d, threshold %u%s\n", p.name.c_str(), p.pin, (unsigned)p.threshold, p.event ? ", short/long events" : "");
    }
}

void Loop() {
#if TOUCH_SUPPORTED
    if (!started) return;
    uint32_t now = millis();
    for (auto& p : pads) {
        if (p.pin < 0) continue;
        uint16_t v = 0;
        if (touch_pad_read_raw_data((touch_pad_t)p.channel, &v) != ESP_OK) v = 0;
        if (v) {
            p.raw = v;
            p.rawSum += v;
            p.rawCount++;
        }
        p.debounce.update(touchIsTouched(v, p.threshold), now);
        bool on = p.debounce.state;
        if (p.event) {
            uint8_t fired = p.clicks.update(on, now);
            if (fired & TOUCH_CLICK_SHORT) {
                Log.printf("Touch %d: %s\n", p.index, SHORT_EVENT);
                pub(p.topic().c_str(), 0, false, "{\"event_type\":\"short_touch\"}");
            }
            if (fired & TOUCH_CLICK_LONG) {
                Log.printf("Touch %d: %s\n", p.index, LONG_EVENT);
                pub(p.topic().c_str(), 0, false, "{\"event_type\":\"long_touch\"}");
            }
        } else if (p.last != (on ? 1 : 0)) {
            if (pub(p.topic().c_str(), 0, true, on ? "ON" : "OFF") || p.last < 0) p.last = on ? 1 : 0;
        }
        if (p.thresholdDirty && pub(p.topic("_threshold").c_str(), 0, true, toStr((int)p.threshold).c_str())) p.thresholdDirty = false;
    }
    if (rawInterval > 0 && now - lastRaw >= (unsigned long)rawInterval * 1000) {
        lastRaw = now;
        for (auto& p : pads) {
            if (p.pin < 0 || !p.rawCount) continue;
            pub(p.topic("_raw").c_str(), 0, false, toStr((unsigned)((p.rawSum + p.rawCount / 2) / p.rawCount)).c_str());
            p.rawSum = p.rawCount = 0;
        }
    }
#endif
}

// Removed pads are cleaned up by Mqtt::PruneStaleDiscovery.
bool SendDiscovery() {
    for (auto& p : pads) {
        if (p.pin < 0) continue;
        bool ok = p.event ? sendEventDiscovery(p.id(), p.name, {SHORT_EVENT, LONG_EVENT}, "button")
                          : sendBinarySensorDiscovery(p.id(), p.name, EC_NONE, DEVICE_CLASS_NONE);
        if (!ok
            || !sendNumberDiscovery(p.id() + "_threshold", p.name + " Threshold", EC_CONFIG, 0, 65535, 1)
            || (rawInterval > 0 && !sendMeasurementSensorDiscovery(p.id() + "_raw", p.name + " Raw", EC_DIAGNOSTIC)))
            return false;
    }
    return true;
}

// On every (re)connect: republish binary states and threshold readbacks (events aren't retained).
bool SendOnline() {
    for (auto& p : pads) {
        if (p.pin < 0) continue;
        if (!p.event && p.last >= 0 && !pub(p.topic().c_str(), 0, true, p.last ? "ON" : "OFF")) return false;
        if (!pub(p.topic("_threshold").c_str(), 0, true, toStr((int)p.threshold).c_str())) return false;
        p.thresholdDirty = false;
    }
    return true;
}

// touch_<n>_threshold/set <count>: applies at once and is saved in the touch setting.
bool Command(const std::string& command, const std::string& pay) {
    for (auto& p : pads) {
        if (command != p.id() + "_threshold") continue;
        float v = toFloat(pay);
        if (!(v >= 0) || v > 65535) {
            Log.printf("Touch %d: bad threshold \"%s\"\n", p.index, pay.c_str());
            p.thresholdDirty = true;
            return true;
        }
        p.threshold = (uint16_t)(v + 0.5f);
        p.thresholdDirty = true;
        if (!saveThreshold(p.index, p.threshold)) Log.printf("Touch %d: threshold not saved\n", p.index);
        Log.printf("Touch %d: threshold %u\n", p.index, (unsigned)p.threshold);
        return true;
    }
    return false;
}
}  // namespace Touch
