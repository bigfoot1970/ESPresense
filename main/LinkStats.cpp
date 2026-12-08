#include "LinkStats.h"

#include <cstdio>
#include <cstring>

#include "esp_attr.h"
#include "esp_timer.h"

namespace LinkStats {
namespace {
constexpr uint32_t MAGIC = 0x4C4B5354;  // "LKST"

// Survives sw/wdt/panic resets (not power-on): the last causes before this boot.
struct Persist {
    uint32_t magic;
    uint8_t wifiReason;
    int8_t wifiRssi;
    int16_t mqttErrno;
    uint16_t wifiDisc;
    uint16_t mqttDisc;
    char restartWhy[16];
};
RTC_NOINIT_ATTR Persist rtc;

char prevBoot[96] = "";  // snapshot of rtc taken at boot

// Since boot.
constexpr int HIST = 8;
uint8_t histReason[HIST];
uint16_t histCount[HIST];
uint16_t wifiDisc = 0, mqttDisc = 0, mqttDiscWifiUp = 0;
uint8_t lastReason = 0;
int8_t lastRssi = 0;
int64_t lastWifiDiscUs = 0, lastMqttDiscUs = 0;
int lastSockErrno = 0, lastTlsErr = 0, lastConnRc = 0, lastErrType = 0;

const char* reasonName(uint8_t r) {
    switch (r) {
        case 1: return "UNSPECIFIED";
        case 2: return "AUTH_EXPIRE";
        case 3: return "AUTH_LEAVE";
        case 4: return "INACTIVITY";
        case 8: return "ASSOC_LEAVE";
        case 15: return "4WAY_TIMEOUT";
        case 34: return "MISSING_ACKS";
        case 200: return "BEACON_TIMEOUT";
        case 201: return "NO_AP_FOUND";
        case 202: return "AUTH_FAIL";
        case 203: return "ASSOC_FAIL";
        case 204: return "HANDSHAKE_TIMEOUT";
        case 205: return "CONNECTION_FAIL";
        case 206: return "AP_TSF_RESET";
        case 207: return "ROAMING";
        default: return "OTHER";
    }
}

void persist() {
    rtc.magic = MAGIC;
    rtc.wifiReason = lastReason;
    rtc.wifiRssi = lastRssi;
    rtc.mqttErrno = (int16_t)lastSockErrno;
    rtc.wifiDisc = wifiDisc;
    rtc.mqttDisc = mqttDisc;
}
}  // namespace

void Init() {
    if (rtc.magic == MAGIC) {
        rtc.restartWhy[sizeof(rtc.restartWhy) - 1] = 0;
        snprintf(prevBoot, sizeof(prevBoot), "wifi %u %s rssi %d x%u; mqtt errno %d x%u; %s", rtc.wifiReason,
                 rtc.wifiReason ? reasonName(rtc.wifiReason) : "-", rtc.wifiRssi, rtc.wifiDisc, rtc.mqttErrno, rtc.mqttDisc,
                 rtc.restartWhy[0] ? rtc.restartWhy : "no wd");
    }
    memset(&rtc, 0, sizeof(rtc));
    persist();
}

void WifiDisconnected(uint8_t reason, int8_t rssi) {
    wifiDisc++;
    lastReason = reason;
    lastRssi = rssi;
    lastWifiDiscUs = esp_timer_get_time();
    for (int i = 0; i < HIST; i++) {
        if (histCount[i] && histReason[i] == reason) {
            histCount[i]++;
            persist();
            return;
        }
        if (!histCount[i]) {
            histReason[i] = reason;
            histCount[i] = 1;
            persist();
            return;
        }
    }
    persist();  // histogram full: still counted in wifiDisc
}

void WifiConnected() {}

void MqttDisconnected(bool wifiAssociated) {
    mqttDisc++;
    if (wifiAssociated) mqttDiscWifiUp++;
    lastMqttDiscUs = esp_timer_get_time();
    persist();
}

void MqttError(int type, int sockErrno, int tlsErr, int connectRc) {
    lastErrType = type;
    if (sockErrno) lastSockErrno = sockErrno;
    if (tlsErr) lastTlsErr = tlsErr;
    if (connectRc) lastConnRc = connectRc;
    persist();
}

void NoteRestart(const char* why) {
    strncpy(rtc.restartWhy, why, sizeof(rtc.restartWhy) - 1);
    rtc.restartWhy[sizeof(rtc.restartWhy) - 1] = 0;
}

void AddTelemetry(JsonDocument& doc) {
    int64_t now = esp_timer_get_time();
    doc["wDisc"] = wifiDisc;
    if (wifiDisc) {
        char b[40];
        snprintf(b, sizeof b, "%u %s rssi %d", lastReason, reasonName(lastReason), lastRssi);
        doc["wLast"] = b;  // copied into the doc
        doc["wAgo"] = (long)((now - lastWifiDiscUs) / 1000000);
        char h[64];
        int n = 0;
        for (int i = 0; i < HIST && histCount[i] && n < (int)sizeof h - 1; i++)
            n += snprintf(h + n, sizeof h - n, "%s%u:%u", i ? "," : "", histReason[i], histCount[i]);
        doc["wHist"] = h;
    }
    doc["mDisc"] = mqttDisc;
    if (mqttDisc) {
        doc["mDiscWifiUp"] = mqttDiscWifiUp;  // MQTT dropped while Wi-Fi stayed associated
        doc["mAgo"] = (long)((now - lastMqttDiscUs) / 1000000);
    }
    if (lastSockErrno || lastTlsErr || lastConnRc) {
        char e[40];
        snprintf(e, sizeof e, "t%d errno %d tls %d rc %d", lastErrType, lastSockErrno, lastTlsErr, lastConnRc);
        doc["mErr"] = e;
    }
    if (prevBoot[0]) doc["prev"] = (const char*)prevBoot;
}
}  // namespace LinkStats
