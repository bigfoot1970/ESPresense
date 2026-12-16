// Wi-Fi CSI motion sensing: ESPectre's lightweight detector fed from this node's own pings.
//
// Traffic: one ICMP echo to the Wi-Fi gateway every 1/csi_pps s (8-byte echo, no payload), only
// while the setting is on and only to the gateway this node is already associated with. The
// gateway's replies carry the CSI; nothing else in range is pinged or measured.
//
// Flow, following ESPectre's runtime/esp_idf/csi_pipeline.cpp:
//   Wi-Fi task: CSI callback -> own ping reply? -> HT20 format checks -> normalize to 64 centered
//               bins -> queue
//   csiTask:    temporal sampler (fixed slots, 70% occupancy floor) -> detector -> every 250 ms
//               update_state() -> startup threshold calibration or 4-on/3-off hit filter
//   loop task:  MQTT publish of state changes
#include "CsiMotion.h"

#include "sdkconfig.h"

#include "Logger.h"
#include "Network.h"
#include "Settings.h"
#include "globals.h"
#include "mqtt.h"
#include "util.h"

#if CONFIG_ESP_WIFI_CSI_ENABLED && (CONFIG_IDF_TARGET_ESP32 || CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32C3)
#define CSI_MOTION_SUPPORTED 1
#endif

#ifdef CSI_MOTION_SUPPORTED

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>

#include "csi_format.h"
#include "csi_payload_normalizer.h"
#include "csi_ping_filter.h"
#include "csi_types.h"
#include "detector_limits.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "CsiMotionEngine.h"

namespace CsiMotion {
namespace {

using namespace espectre;

constexpr uint32_t kPpsMin = 10, kPpsMax = 100, kPpsDefault = 100;  // 100 = ESPectre's validated rate
constexpr uint32_t kMinOccMin = 30, kMinOccMax = 100, kMinOccDefault = 70;  // 70 = ESPectre's floor
constexpr uint32_t kHoldMax = 600, kHoldDefault = 0;  // s; 0 = ESPectre's raw on/off
constexpr uint32_t kDropStreakReset = 8;       // ESPectre's DETECTOR_RESET_DROP_STREAK
constexpr UBaseType_t kQueueLen = 20;
constexpr uint32_t kTaskStack = 4608;
constexpr int kIcmpTos = 46 << 2;              // DSCP EF, as ESPectre: asks WMM for low latency

// ---- settings (written by the MQTT task, read by csiTask) ----
std::atomic<bool> enabled{false};
std::atomic<uint32_t> pps{kPpsDefault};
std::atomic<uint32_t> minOcc{kMinOccDefault};
std::atomic<uint32_t> holdSec{kHoldDefault};
std::atomic<float> thresholdSetting{0};  // 0 = calibrate at start
std::atomic<uint32_t> settingsGen{0};    // bumped on any change csiTask has to apply
std::atomic<bool> recalibrate{false};

// ---- capture side (Wi-Fi task) ----
struct Frame {
    uint32_t rxTs;
    uint32_t cbUs;
    int8_t rssi;
    bool reset;
    int8_t csi[HT20_CSI_LEN];
};

QueueHandle_t frameQ = nullptr;
std::atomic<bool> capturing{false};
CsiPingFilterConfig filterCfg;  // written only while capturing is false
CsiRetransmissionFilter retx;
int8_t remapScratch[HT20_CSI_LEN];
int8_t rotateScratch[HT20_CSI_LEN];
Ht20BinLayout cbLayout = Ht20BinLayout::UNKNOWN;
NormalizedCSIPayloadTag cbLastTag = NormalizedCSIPayloadTag::NONE;
bool cbHasAccepted = false;
uint8_t cbChannel = 0;
uint32_t cbDropStreak = 0;
std::atomic<uint32_t> nReplies{0}, nFormatDrops{0}, nQueueDrops{0};
// Why replies were unusable: legacy (non-HT) rate, 40 MHz, or anything else (rx error, length).
std::atomic<uint32_t> nNonHt{0}, nHt40{0}, nOtherFmt{0};
// HT20 replies dropped by the hardware (rx error), and HT20 replies whose first word was invalid
// with a layout the null bins couldn't tell; on the classic ESP32 the layout is known (assumed).
std::atomic<uint32_t> nRxErr{0}, nFwi{0}, nFwiAssumed{0};
std::atomic<uint8_t> lastClassicNull{0}, lastCenteredNull{0};
std::atomic<uint16_t> lastLen{0};

bool isHt20(const wifi_pkt_rx_ctrl_t& rx) { return rx.sig_mode == 1U && rx.cwb == 0U; }

void resetCaptureState() {
    retx.reset();
    cbLayout = Ht20BinLayout::UNKNOWN;
    cbLastTag = NormalizedCSIPayloadTag::NONE;
    cbHasAccepted = false;
    cbChannel = 0;
    cbDropStreak = 0;
}

void csiRx(void*, wifi_csi_info_t* info) {
    if (!capturing.load(std::memory_order_acquire) || info == nullptr) return;
    if (!csi_is_own_ping_reply(info, filterCfg) || !retx.admit(*info)) return;
    nReplies.fetch_add(1, std::memory_order_relaxed);

    lastLen.store(info->len, std::memory_order_relaxed);
    if (info->rx_ctrl.sig_mode != 1U) {
        nNonHt.fetch_add(1, std::memory_order_relaxed);
    } else if (info->rx_ctrl.cwb != 0U) {
        nHt40.fetch_add(1, std::memory_order_relaxed);
    }
    bool ok = info->rx_ctrl.rx_state == 0U && isHt20(info->rx_ctrl) && info->buf != nullptr && info->len > 0 && (info->len % 2U) == 0U;
    if (info->rx_ctrl.rx_state != 0U) nRxErr.fetch_add(1, std::memory_order_relaxed);
    Ht20BinLayout fwiLayout = Ht20BinLayout::UNKNOWN;
    if (ok && info->first_word_invalid) {
        // Usable only when the full-width layout tells which bins the invalid word covers.
        nFwi.fetch_add(1, std::memory_order_relaxed);
        const bool fullWidth = info->len == HT20_CSI_LEN || info->len == HT20_CSI_LEN * 2U;
        if (fullWidth) {
            fwiLayout = detect_ht20_bin_layout(info->buf, HT20_CSI_LEN, true);
            if (fwiLayout == Ht20BinLayout::UNKNOWN) {
                lastClassicNull.store(ht20_bins_with_energy(info->buf, HT20_CLASSIC_ONLY_NULL_BINS, sizeof(HT20_CLASSIC_ONLY_NULL_BINS)),
                                      std::memory_order_relaxed);
                lastCenteredNull.store(ht20_bins_with_energy(info->buf, HT20_CENTERED_ONLY_NULL_BINS, sizeof(HT20_CENTERED_ONLY_NULL_BINS), true),
                                       std::memory_order_relaxed);
#if CONFIG_IDF_TARGET_ESP32
                // The classic ESP32 always delivers HT-LTF as 0..31, -32..-1 (Espressif's CSI docs);
                // the invalid word is then DC and +1, outside the detector's band.
                fwiLayout = Ht20BinLayout::CLASSIC;
                nFwiAssumed.fetch_add(1, std::memory_order_relaxed);
#endif
            }
        }
        ok = fwiLayout != Ht20BinLayout::UNKNOWN;
    }
    NormalizedCSIPayload n{};
    if (ok) {
        n = normalize_ht20_csi_payload(info->buf, info->len, remapScratch, sizeof(remapScratch));
        ok = n.valid() && n.len == HT20_CSI_LEN;
    }
    if (!ok) {
        if (info->rx_ctrl.sig_mode == 1U && info->rx_ctrl.cwb == 0U) nOtherFmt.fetch_add(1, std::memory_order_relaxed);
        nFormatDrops.fetch_add(1, std::memory_order_relaxed);
        cbDropStreak++;
        return;
    }

    bool reset = cbDropStreak >= kDropStreakReset || (cbHasAccepted && n.tag != cbLastTag);
    cbDropStreak = 0;
    const uint8_t channel = info->rx_ctrl.channel;
    if (cbChannel != 0 && channel != cbChannel) {  // new channel: new layout, stale history
        cbLayout = Ht20BinLayout::UNKNOWN;
        reset = true;
    }
    cbChannel = channel;

    if (info->first_word_invalid) {
        cbLayout = fwiLayout;
        if (n.data != remapScratch) std::memcpy(remapScratch, n.data, HT20_CSI_LEN);
        std::memset(remapScratch, 0, 4);
        n.data = remapScratch;
    }
    if (cbLayout == Ht20BinLayout::UNKNOWN) {
        const Ht20BinLayout detected = detect_ht20_bin_layout(n.data, HT20_CSI_LEN);
        if (detected != Ht20BinLayout::UNKNOWN) cbLayout = detected;
    }
    bool rotated = false;
    if (cbLayout == Ht20BinLayout::CLASSIC) {  // the classic ESP32 delivers 0..31, -32..-1
        rotate_ht20_classic_to_centered(n.data, rotateScratch);
        n.data = rotateScratch;
        rotated = true;
    }
    cbLastTag = n.tag;
    cbHasAccepted = true;

    Frame f;
    f.rxTs = info->rx_ctrl.timestamp;
    f.cbUs = (uint32_t)esp_timer_get_time();
    f.rssi = info->rx_ctrl.rssi;
    f.reset = reset;
    std::memcpy(f.csi, n.data, HT20_CSI_LEN);
    prepare_ht20_detector_input(f.csi, HT20_CSI_LEN, false, info->first_word_invalid,
                                rotated ? Ht20BinLayout::CLASSIC : Ht20BinLayout::CENTERED);
    if (xQueueSend(frameQ, &f, 0) != pdTRUE) nQueueDrops.fetch_add(1, std::memory_order_relaxed);
}

// ---- shared state for the loop task / telemetry ----
portMUX_TYPE statMux = portMUX_INITIALIZER_UNLOCKED;
struct Stats {
    bool armed = false, calibrating = false, ready = false, motion = false;
    float score = 0, threshold = 0;
    uint32_t windowSlots = 0, occupancy = 0;
    uint32_t sent = 0, sendErrors = 0, slots = 0, arms = 0, calOk = 0, calFail = 0;
    uint32_t stack = 0;
} stats;
std::atomic<bool> taskAlive{false};

template <typename F>
void withStats(F f) {
    portENTER_CRITICAL(&statMux);
    f(stats);
    portEXIT_CRITICAL(&statMux);
}

// ---- detection (csiTask) ----
// The pipeline itself is in CsiMotionEngine.h (host-tested); this adds logging and stats.
struct Detection {
    Engine engine;
    uint32_t lastSlots = 0;

    bool configure(uint32_t rate, uint32_t occ) {
        if (!engine.configure(rate, (uint8_t)occ)) return false;
        engine.setHold(holdSec.load());
        return true;
    }

    void applyThreshold() {
        const float t = thresholdSetting.load();
        if (t <= 0) Log.println("CSI motion: calibrating threshold (keep the room still for ~10 s)");
        engine.applyThreshold(t);
        publish();
    }

    void startCalibration() {
        Log.println("CSI motion: calibrating threshold (keep the room still for ~10 s)");
        engine.startCalibration();
        publish();
    }

    void processFrame(const Frame& f) {
        const uint32_t queueAge = (uint32_t)esp_timer_get_time() - f.cbUs;
        const bool evaluated = engine.processFrame(f.csi, f.rxTs, f.rxTs + queueAge, f.rssi, f.reset);
        switch (engine.takeCalResult()) {
            case Engine::CalResult::Ok:
                Log.printf("CSI motion: calibrated, threshold %.3f\n", engine.threshold());
                withStats([](Stats& s) { s.calOk++; });
                break;
            case Engine::CalResult::Rejected:
            case Engine::CalResult::Failed:
                Log.printf("CSI motion: calibration failed (motion kept crossing?); keeping threshold %.3f\n", engine.threshold());
                withStats([](Stats& s) { s.calFail++; });
                break;
            case Engine::CalResult::None:
                break;
        }
        if (evaluated) publish();
    }

    void publish() {
        const bool ready = engine.ready(), motion = engine.motion(), cal = engine.calibrating();
        const float score = engine.score(), thr = engine.threshold();
        const uint32_t occ = engine.occupancy(), slots = engine.windowSlots(), done = engine.slotsProcessed();
        const uint32_t newSlots = done - lastSlots;
        lastSlots = done;
        withStats([&](Stats& s) {
            s.ready = ready;
            s.motion = motion;
            if (ready) s.score = score;
            s.threshold = thr;
            s.occupancy = occ;
            s.windowSlots = slots;
            s.calibrating = cal;
            s.slots += newSlots;
        });
    }
};

uint16_t internetChecksum(const uint8_t* p, size_t len) {
    uint32_t sum = 0;
    for (; len >= 2; p += 2, len -= 2) sum += (uint32_t(p[0]) << 8) | p[1];
    if (len) sum += uint32_t(p[0]) << 8;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)~sum;
}

struct Pinger {
    int sock = -1;
    sockaddr_in dest{};
    uint16_t id = 0, seq = 0;

    bool open(uint32_t gatewayIp, uint16_t identifier) {
        close();
        sock = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
        if (sock < 0) return false;
        int tos = kIcmpTos;
        setsockopt(sock, IPPROTO_IP, IP_TOS, &tos, sizeof(tos));
        int flags = fcntl(sock, F_GETFL, 0);
        fcntl(sock, F_SETFL, flags | O_NONBLOCK);
        dest = {};
        dest.sin_family = AF_INET;
        dest.sin_addr.s_addr = gatewayIp;
        id = identifier;
        return true;
    }
    void close() {
        if (sock >= 0) ::close(sock);
        sock = -1;
    }
    void drain() {  // lwIP keeps replies for the raw socket; bounded per send, as ESPectre does
        uint8_t buf[64];
        for (int i = 0; i < 16 && recv(sock, buf, sizeof(buf), MSG_DONTWAIT) > 0; i++) {
        }
    }
    bool send() {
        uint8_t pkt[8] = {8, 0, 0, 0, uint8_t(id >> 8), uint8_t(id), 0, 0};
        ++seq;
        pkt[6] = uint8_t(seq >> 8);
        pkt[7] = uint8_t(seq);
        uint16_t c = internetChecksum(pkt, sizeof(pkt));
        pkt[2] = uint8_t(c >> 8);
        pkt[3] = uint8_t(c);
        return sendto(sock, pkt, sizeof(pkt), 0, (const sockaddr*)&dest, sizeof(dest)) == (int)sizeof(pkt);
    }
};

bool staAddress(esp_netif_ip_info_t& ip) {
    if (!Network::isOnline()) return false;
    esp_netif_t* sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    return sta && esp_netif_get_ip_info(sta, &ip) == ESP_OK && ip.ip.addr != 0 && ip.gw.addr != 0;
}

void disarm(Pinger& pinger) {
    if (capturing.exchange(false)) {
        esp_wifi_set_csi(false);
        esp_wifi_set_csi_rx_cb(nullptr, nullptr);
    }
    pinger.close();
    xQueueReset(frameQ);
    withStats([](Stats& s) {
        s.armed = s.calibrating = s.ready = s.motion = false;
        s.occupancy = 0;
    });
}

bool arm(Detection& e, Pinger& pinger, const esp_netif_ip_info_t& ip, uint32_t rate, uint32_t occ) {
    CsiPingFilterConfig cfg;
    if (esp_wifi_get_mac(WIFI_IF_STA, cfg.local_mac) != ESP_OK) return false;
    cfg.local_ip = ip.ip.addr;
    cfg.gateway_ip = ip.gw.addr;
    cfg.icmp_identifier = (uint16_t)(esp_random() | 1);
    if (!e.configure(rate, occ)) {
        Log.println("CSI motion: out of memory for the detector");
        return false;
    }
    if (!pinger.open(cfg.gateway_ip, cfg.icmp_identifier)) {
        Log.printf("CSI motion: can't open ICMP socket (errno %d)\n", errno);
        return false;
    }
    filterCfg = cfg;
    resetCaptureState();
    xQueueReset(frameQ);
    // Classic ESP32 family: HT-LTF only, no merging/filtering, as ESPectre's HT20 profile.
    wifi_csi_config_t csiCfg = {};
    csiCfg.lltf_en = false;
    csiCfg.htltf_en = true;
    csiCfg.stbc_htltf2_en = false;
    csiCfg.ltf_merge_en = false;
    csiCfg.channel_filter_en = false;
    csiCfg.manu_scale = false;
    csiCfg.shift = 0;
    csiCfg.dump_ack_en = false;
    esp_err_t err = esp_wifi_set_csi_config(&csiCfg);
    if (err == ESP_OK) err = esp_wifi_set_csi_rx_cb(csiRx, nullptr);
    if (err == ESP_OK) {
        capturing.store(true, std::memory_order_release);
        err = esp_wifi_set_csi(true);
    }
    if (err != ESP_OK) {
        Log.printf("CSI motion: can't enable CSI: %s\n", esp_err_to_name(err));
        capturing.store(false);
        esp_wifi_set_csi_rx_cb(nullptr, nullptr);
        pinger.close();
        return false;
    }
    e.applyThreshold();
    char gw[16];
    esp_ip4addr_ntoa(&ip.gw, gw, sizeof(gw));
    Log.printf("CSI motion: on, pinging gateway %s at %lu/s\n", gw, (unsigned long)rate);
    withStats([](Stats& s) {
        s.armed = true;
        s.arms++;
    });
    return true;
}

// ESPectre's detector reads 20 MHz (HT20) frames only. An ESP32 station defaults to 20/40 MHz,
// and an AP running 40 MHz then answers in HT40, which leaves nothing to read. Pin the station
// to HT20 (ESPectre does the same); it only applies at association, so re-associate once.
void pinHt20() {
    wifi_bandwidth_t bw;
    if (esp_wifi_get_bandwidth(WIFI_IF_STA, &bw) == ESP_OK && bw == WIFI_BW_HT20) return;
    if (esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20) != ESP_OK) return;
    if (Network::isOnline()) {
        Log.println("CSI motion: re-associating at 20 MHz");
        esp_wifi_disconnect();  // the loop's reconnect brings it back
    }
}

void csiTask(void*) {
    auto* e = new (std::nothrow) Detection();
    Pinger pinger;
    pinHt20();
    if (e) {
        esp_netif_ip_info_t armedIp{};
        bool armed = false;
        uint32_t armedRate = 0, armedOcc = 0, seenGen = settingsGen.load();
        int64_t nextSend = 0, nextCheck = 0, retryAt = 0;
        while (enabled.load()) {
            const int64_t now = esp_timer_get_time();
            const uint32_t gen = settingsGen.load();
            if (now >= nextCheck || gen != seenGen) {  // once a second: link still the same?
                nextCheck = now + 1000000;
                if (armed) e->engine.setHold(holdSec.load());
                esp_netif_ip_info_t ip;
                const bool up = staAddress(ip);
                const uint32_t rate = std::clamp<uint32_t>(pps.load(), kPpsMin, kPpsMax);
                const uint32_t occ = std::clamp<uint32_t>(minOcc.load(), kMinOccMin, kMinOccMax);
                const bool moved = armed && (!up || ip.ip.addr != armedIp.ip.addr || ip.gw.addr != armedIp.gw.addr || rate != armedRate || occ != armedOcc);
                if (moved) {
                    disarm(pinger);
                    armed = false;
                }
                if (!armed && up && now >= retryAt) {
                    armed = arm(*e, pinger, ip, rate, occ);
                    if (armed) {
                        armedIp = ip;
                        armedRate = rate;
                        armedOcc = occ;
                        nextSend = now;
                    } else {
                        disarm(pinger);
                        retryAt = now + 30000000;  // don't hammer a failing setup
                    }
                } else if (armed && gen != seenGen) {
                    e->applyThreshold();  // threshold setting changed
                }
                seenGen = gen;
            }
            if (armed && recalibrate.exchange(false)) e->startCalibration();

            if (armed && now >= nextSend) {
                pinger.drain();
                bool ok = pinger.send();
                withStats([&](Stats& s) { ok ? s.sent++ : s.sendErrors++; });
                const int64_t period = 1000000 / armedRate;
                nextSend += period;
                if (nextSend < now) nextSend = now + period;  // fell behind: don't burst
            }

            int64_t until = armed ? nextSend : now + 200000;
            if (until > nextCheck) until = nextCheck;
            const int64_t waitMs = (until - esp_timer_get_time() + 999) / 1000;
            Frame f;
            if (xQueueReceive(frameQ, &f, waitMs > 0 ? pdMS_TO_TICKS((uint32_t)waitMs) : 0) == pdTRUE) {
                if (armed) e->processFrame(f);
                // Bounded drain of what's already queued, so the ping cadence holds.
                for (int i = 0; i < 8 && xQueueReceive(frameQ, &f, 0) == pdTRUE; i++)
                    if (armed) e->processFrame(f);
            }
            withStats([](Stats& s) { s.stack = uxTaskGetStackHighWaterMark(nullptr); });
        }
    }
    disarm(pinger);
    delete e;
    Log.println("CSI motion: off");
    taskAlive.store(false);
    vTaskDelete(nullptr);
}

// ---- loop-task side ----
bool lastPubMotion = false, motionPublished = false;
unsigned long lastScoreMs = 0;
uint32_t teleReplies = 0, teleSlots = 0, teleSent = 0;
unsigned long teleMs = 0;

bool parseOnOff(const std::string& s) {
    return s == "ON" || s == "on" || s == "1" || s == "true" || s == "TRUE" || s == "yes";
}

std::string fmtThreshold(float t) { return t > 0 ? Sprintf("%g", (double)t) : std::string("0"); }

}  // namespace

bool WantsHt20() { return enabled.load(); }

void ConnectToWifi() {
    enabled = Settings::checkbox("csi_motion", false, "Wi-Fi CSI motion sensing (experimental; pings the gateway)");
    pps = (uint32_t)Settings::integer("csi_pps", kPpsMin, kPpsMax, kPpsDefault, "CSI ping rate per second (10-100)");
    minOcc = (uint32_t)Settings::integer("csi_min_occ", kMinOccMin, kMinOccMax, kMinOccDefault, "CSI minimum slot fill % before detecting (30-100, ESPectre 70)");
    holdSec = (uint32_t)Settings::integer("csi_hold", 0, kHoldMax, kHoldDefault, "CSI motion hold in seconds after the last motion (0-600, 0 = off)");
    float t = Settings::floating("csi_threshold", 0, 1, 0, "CSI motion threshold 0-1 (0 = calibrate after start)");
    thresholdSetting = (t > 0 && t < 1) ? t : 0;
}

void Loop() {
    if (enabled.load() && !taskAlive.load()) {
        if (!frameQ) frameQ = xQueueCreate(kQueueLen, sizeof(Frame));
        if (frameQ) {
            taskAlive.store(true);
            if (xTaskCreate(csiTask, "csiTask", kTaskStack, nullptr, 3, nullptr) != pdPASS) {
                taskAlive.store(false);
                Log.println("CSI motion: can't start task");
            }
        }
    }
    if (!Mqtt::connected()) return;

    Stats s;
    withStats([&](Stats& st) { s = st; });
    const bool motion = enabled.load() && s.motion;
    if (!enabled.load() && !lastPubMotion) return;  // never on: publish nothing
    if (!motionPublished || motion != lastPubMotion) {
        if (pub((roomsTopic + "/csi_motion").c_str(), 0, true, motion ? "ON" : "OFF")) {
            motionPublished = true;
            lastPubMotion = motion;
        }
    }
    const unsigned long now = millis();
    if (enabled.load() && s.armed && s.ready && !s.calibrating && now - lastScoreMs >= 5000) {
        lastScoreMs = now;
        pub((roomsTopic + "/csi_motion_score").c_str(), 0, false, toStr(s.score, 2).c_str());
    }
}

bool SendOnline() {
    motionPublished = false;  // republish the retained state too
    return pub((roomsTopic + "/csi_sensing").c_str(), 0, true, enabled.load() ? "ON" : "OFF")
        && pub((roomsTopic + "/csi_pps").c_str(), 0, true, toStr((unsigned long)pps.load()).c_str())
        && pub((roomsTopic + "/csi_hold").c_str(), 0, true, toStr((unsigned long)holdSec.load()).c_str())
        && pub((roomsTopic + "/csi_min_occ").c_str(), 0, true, toStr((unsigned long)minOcc.load()).c_str())
        && pub((roomsTopic + "/csi_threshold").c_str(), 0, true, fmtThreshold(thresholdSetting.load()).c_str());
}

bool SendDiscovery() {
    if (!sendSwitchDiscovery("csi_sensing", "CSI Sensing", EC_CONFIG)) return false;
    if (!enabled.load()) return true;  // motion entities only while sensing is on (the rest get pruned)
    return sendBinarySensorDiscovery("csi_motion", "CSI Motion", EC_NONE, "motion")
        && sendSensorDiscovery("CSI Motion Score", EC_DIAGNOSTIC)
        && sendTeleSensorDiscovery("CSI Occupancy", EC_DIAGNOSTIC, "{{ value_json.csiOcc }}", DEVICE_CLASS_NONE, "%");
}

bool Command(const std::string& command, const std::string& pay, bool* rediscover) {
    if (command == "csi_sensing") {
        bool on = parseOnOff(pay);
        Settings::spurt("/csi_motion", on ? "1" : "0");
        if (on != enabled.exchange(on)) *rediscover = true;
        settingsGen++;
        return true;
    }
    if (command == "csi_pps") {
        long v = pay.empty() ? (long)kPpsDefault : strtol(pay.c_str(), nullptr, 10);
        uint32_t r = (uint32_t)std::clamp<long>(v, kPpsMin, kPpsMax);
        pps = r;
        Settings::spurt("/csi_pps", toStr((unsigned long)r));
        settingsGen++;
        return true;
    }
    if (command == "csi_hold") {
        long v = pay.empty() ? (long)kHoldDefault : strtol(pay.c_str(), nullptr, 10);
        uint32_t r = (uint32_t)std::clamp<long>(v, 0, kHoldMax);
        holdSec = r;
        Settings::spurt("/csi_hold", toStr((unsigned long)r));
        return true;  // csiTask picks it up within 1 s; no re-arm, so no recalibration
    }
    if (command == "csi_min_occ") {
        long v = pay.empty() ? (long)kMinOccDefault : strtol(pay.c_str(), nullptr, 10);
        uint32_t r = (uint32_t)std::clamp<long>(v, kMinOccMin, kMinOccMax);
        minOcc = r;
        Settings::spurt("/csi_min_occ", toStr((unsigned long)r));
        settingsGen++;
        return true;
    }
    if (command == "csi_threshold") {
        float t = pay.empty() ? 0 : toFloat(pay);
        if (!(t > 0 && t < 1)) t = 0;  // 0, junk, NaN or >=1: calibrate
        thresholdSetting = t;
        Settings::spurt("/csi_threshold", fmtThreshold(t));
        settingsGen++;
        return true;
    }
    if (command == "csi_recalibrate") {
        recalibrate = true;
        return true;
    }
    return false;
}

void AddTelemetry(JsonDocument& doc) {
    if (!enabled.load()) return;
    Stats s;
    withStats([&](Stats& st) { s = st; });
    const unsigned long now = millis();
    const uint32_t replies = nReplies.load();
    if (teleMs && now > teleMs) {
        const float dt = (now - teleMs) / 1000.0f;
        doc["csiRx"] = roundf((replies - teleReplies) / dt * 10) / 10;  // replies with CSI per s
        doc["csiPps"] = roundf((s.slots - teleSlots) / dt * 10) / 10;   // slots fed to the detector per s
        doc["csiTx"] = roundf((s.sent - teleSent) / dt * 10) / 10;      // pings sent per s
    }
    teleMs = now;
    teleReplies = replies;
    teleSlots = s.slots;
    teleSent = s.sent;
    doc["csiOcc"] = s.windowSlots ? (100 * s.occupancy + s.windowSlots / 2) / s.windowSlots : 0;
    if (holdSec.load()) doc["csiHold"] = holdSec.load();
    if (minOcc.load() != kMinOccDefault) doc["csiMinOcc"] = minOcc.load();
    doc["csiThr"] = roundf(s.threshold * 1000) / 1000;
    if (s.ready) doc["csiSc"] = roundf(s.score * 1000) / 1000;
    doc["csiSt"] = !s.armed ? "off" : s.calibrating ? "cal" : s.ready ? "ok" : "fill";
    if (auto d = nFormatDrops.load()) doc["csiFmt"] = d;
    if (nNonHt.load() || nHt40.load() || nOtherFmt.load())
        doc["csiWhy"] = Sprintf("legacy %lu ht40 %lu other %lu len %u", (unsigned long)nNonHt.load(), (unsigned long)nHt40.load(),
                                (unsigned long)nOtherFmt.load(), (unsigned)lastLen.load());
    if (nRxErr.load() || nFwi.load())
        doc["csiFwi"] = Sprintf("rxerr %lu fwi %lu assumed %lu null %u/%u", (unsigned long)nRxErr.load(), (unsigned long)nFwi.load(),
                                (unsigned long)nFwiAssumed.load(), (unsigned)lastClassicNull.load(), (unsigned)lastCenteredNull.load());
    wifi_bandwidth_t bw;
    if (esp_wifi_get_bandwidth(WIFI_IF_STA, &bw) == ESP_OK) doc["csiBw"] = bw == WIFI_BW_HT20 ? 20 : 40;
    if (auto d = nQueueDrops.load()) doc["csiQd"] = d;
    if (s.sendErrors) doc["csiTxErr"] = s.sendErrors;
    if (s.calFail) doc["csiCalFail"] = s.calFail;
    if (s.stack) doc["csiStack"] = s.stack;
}

}  // namespace CsiMotion

#else  // no CSI on this target/build

namespace CsiMotion {
void ConnectToWifi() {}
void Loop() {}
bool SendDiscovery() { return true; }
bool SendOnline() { return true; }
bool Command(const std::string&, const std::string&, bool*) { return false; }
void AddTelemetry(JsonDocument&) {}
bool WantsHt20() { return false; }
}  // namespace CsiMotion

#endif
