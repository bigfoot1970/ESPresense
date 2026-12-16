#pragma once
// ESPHome port: the ESPresense defaults the fingerprint code uses (from main/defaults.h).
#define CHANNEL "espresense"
#define DEFAULT_MAX_DISTANCE 16
#define DEFAULT_QUERY ""
#define DEFAULT_REQUERY_MS 300000
#define DEFAULT_INCLUDE ""
#define DEFAULT_EXCLUDE ""
#define DEFAULT_KNOWN_MACS ""
#define DEFAULT_BLE_ALLOW "tile ibeacon"
#define DEFAULT_KNOWN_IRKS ""
#define DEFAULT_RX_REF_RSSI (-65)
#define DEFAULT_TX_REF_RSSI (-59)
#define DEFAULT_ABSORPTION (2.7)
#define DEFAULT_FORGET_MS 150000
#define DEFAULT_SKIP_DISTANCE 0.5
#define DEFAULT_SKIP_MS 5000
#define DEFAULT_RSSI_WINDOW_MS 15000
#define DEFAULT_MAX_DIVISOR 10
#define DEFAULT_COUNT_ENTER 2.0f
#define DEFAULT_COUNT_EXIT 4.0f
#define DEFAULT_COUNT_MS 10000
#define DEFAULT_COUNT_IDS ""
#define DEFAULT_MAX_FINGERPRINTS 45  // classic ESP32 value
#define DEFAULT_RX_OFFSET_RSSI 0
#ifndef MAX_TIME_SLOTS
#define MAX_TIME_SLOTS 64
#endif
