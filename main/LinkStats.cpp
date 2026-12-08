#include "LinkStats.h"

#include <cstdio>
#include <cstring>

#include "esp_attr.h"
#include "esp_log.h"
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
    char mqttWhy[48];  // last esp-mqtt/transport error line
};
RTC_NOINIT_ATTR Persist rtc;

char prevBoot[160] = "";  // snapshot of rtc taken at boot

// Since boot.
constexpr int HIST = 8;
uint8_t histReason[HIST];
uint16_t histCount[HIST];
uint16_t wifiDisc = 0, mqttDisc = 0, mqttDiscWifiUp = 0;
uint8_t lastReason = 0;
int8_t lastRssi = 0;
int64_t lastWifiDiscUs = 0, lastMqttDiscUs = 0;
int lastSockErrno = 0, lastTlsErr = 0, lastConnRc = 0, lastErrType = 0;

// mwhy: esp-mqtt logs why it aborts (write timeout, no PINGRESP, read error) but never says so in
// an event, so catch its error lines on the way to the console.
enum Cat { C_WRITE, C_PING, C_READ, C_CONNECT, C_OTHER, C_N };
const char* const catName[C_N] = {"write", "ping", "read", "connect", "other"};
uint16_t catCount[C_N];
char mqttWhy[64] = "";
int64_t lastWhyUs = 0;
vprintf_like_t prevVprintf = nullptr;

void noteMqttLine(const char* line) {
    // line: "E (123) mqtt_client: Writing failed: errno=113" (maybe with color codes)
    const char* m = strstr(line, "mqtt_client: ");
    const char* t = m ? m : strstr(line, "transport");
    if (!t) return;
    const char* msg = m ? m + 13 : t;
    Cat c = C_OTHER;
    if (strstr(msg, "PING_RESP")) c = C_PING;
    else if (strstr(msg, "rit") || strstr(msg, "send")) c = C_WRITE;  // Writing failed / didn't complete / Error write / Error sending
    else if (strstr(msg, "read") || strstr(msg, "receive") || strstr(msg, "EOF")) c = C_READ;
    else if (strstr(msg, "onnect")) c = C_CONNECT;
    catCount[c]++;
    lastWhyUs = esp_timer_get_time();
    size_t n = 0;
    for (const char* q = msg; *q && *q != '\n' && *q != '\x1b' && n < sizeof(mqttWhy) - 1; q++) mqttWhy[n++] = *q;
    mqttWhy[n] = 0;
    strncpy(rtc.mqttWhy, mqttWhy, sizeof(rtc.mqttWhy) - 1);
    rtc.mqttWhy[sizeof(rtc.mqttWhy) - 1] = 0;
}

int logHook(const char* fmt, va_list args) {
    if (fmt && fmt[0]) {
        char buf[128];
        va_list copy;
        va_copy(copy, args);
        vsnprintf(buf, sizeof buf, fmt, copy);  /* Flawfinder: ignore */
        va_end(copy);
        if (strstr(buf, "mqtt_client: ") || strstr(buf, " transport")) noteMqttLine(buf);
    }
    return prevVprintf ? prevVprintf(fmt, args) : vprintf(fmt, args);  /* Flawfinder: ignore */
}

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
        rtc.mqttWhy[sizeof(rtc.mqttWhy) - 1] = 0;
        snprintf(prevBoot, sizeof(prevBoot), "wifi %u %s rssi %d x%u; mqtt x%u %s; %s", rtc.wifiReason,
                 rtc.wifiReason ? reasonName(rtc.wifiReason) : "-", rtc.wifiRssi, rtc.wifiDisc, rtc.mqttDisc,
                 rtc.mqttWhy[0] ? rtc.mqttWhy : "-", rtc.restartWhy[0] ? rtc.restartWhy : "no wd");
    }
    memset(&rtc, 0, sizeof(rtc));
    persist();
    if (!prevVprintf) prevVprintf = esp_log_set_vprintf(logHook);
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
    if (mqttWhy[0]) {
        doc["mWhy"] = (const char*)mqttWhy;
        doc["mWhyAgo"] = (long)((now - lastWhyUs) / 1000000);
        char c[64];
        int n = 0;
        for (int i = 0; i < C_N; i++)
            if (catCount[i]) n += snprintf(c + n, sizeof c - n, "%s%s:%u", n ? "," : "", catName[i], catCount[i]);
        doc["mCat"] = c;
    }
    if (prevBoot[0]) doc["prev"] = (const char*)prevBoot;
}
}  // namespace LinkStats
