#pragma once
// ESPHome port of ESPresense's Ble.h: the advertisement parser and scan whitelist only.
// The firmware's NimBLE host (scanning, GATT client, enrollment peripheral) is replaced by
// ESPHome's esp32_ble_tracker raw advertisement stream, so the few NimBLE types the
// fingerprint code uses (ble_addr_t, ble_uuid_any_t, AD type constants) are defined here.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

// --- NimBLE-compatible types (layout and values as in host/ble_hs_adv.h, host/ble_uuid.h) ---
#define BLE_ADDR_PUBLIC 0x00
#define BLE_ADDR_RANDOM 0x01
#define BLE_ADDR_PUBLIC_ID 0x02
#define BLE_ADDR_RANDOM_ID 0x03

#define BLE_HS_ADV_TYPE_FLAGS 0x01
#define BLE_HS_ADV_TYPE_INCOMP_UUIDS16 0x02
#define BLE_HS_ADV_TYPE_COMP_UUIDS16 0x03
#define BLE_HS_ADV_TYPE_INCOMP_UUIDS32 0x04
#define BLE_HS_ADV_TYPE_COMP_UUIDS32 0x05
#define BLE_HS_ADV_TYPE_INCOMP_UUIDS128 0x06
#define BLE_HS_ADV_TYPE_COMP_UUIDS128 0x07
#define BLE_HS_ADV_TYPE_INCOMP_NAME 0x08
#define BLE_HS_ADV_TYPE_COMP_NAME 0x09
#define BLE_HS_ADV_TYPE_TX_PWR_LVL 0x0a
#define BLE_HS_ADV_TYPE_SVC_DATA_UUID16 0x16
#define BLE_HS_ADV_TYPE_SVC_DATA_UUID32 0x20
#define BLE_HS_ADV_TYPE_SVC_DATA_UUID128 0x21
#define BLE_HS_ADV_TYPE_MFG_DATA 0xff

#define BLE_HS_EUNKNOWN 17

enum { BLE_UUID_TYPE_16 = 16, BLE_UUID_TYPE_32 = 32, BLE_UUID_TYPE_128 = 128 };
#define BLE_UUID_STR_LEN 37

typedef struct {
    uint8_t type;
    uint8_t val[6];  // little-endian: val[0] is the last byte of the printed MAC
} ble_addr_t;

typedef struct { uint8_t type; } ble_uuid_t;
typedef struct { ble_uuid_t u; uint16_t value; } ble_uuid16_t;
typedef struct { ble_uuid_t u; uint32_t value; } ble_uuid32_t;
typedef struct { ble_uuid_t u; uint8_t value[16]; } ble_uuid128_t;  // little-endian
typedef union {
    ble_uuid_t u;
    ble_uuid16_t u16;
    ble_uuid32_t u32;
    ble_uuid128_t u128;
} ble_uuid_any_t;

int ble_uuid_cmp(const ble_uuid_t *a, const ble_uuid_t *b);
int ble_uuid_init_from_buf(ble_uuid_any_t *u, const void *buf, size_t len);
char *ble_uuid_to_str(const ble_uuid_t *u, char *dst);

namespace Ble {

// One advertisement report (advert + merged scan response, as ESPHome delivers it).
class Advert {
   public:
    Advert(const ble_addr_t &a, int8_t rssi, uint8_t eventType, const uint8_t *data, uint8_t len)
        : addr(a), rssi(rssi), eventType(eventType), data(data), len(len) {}

    const ble_addr_t &getAddress() const { return addr; }
    uint8_t getAddressType() const { return addr.type; }
    int8_t getRSSI() const { return rssi; }
    uint8_t getAdvType() const { return eventType; }

    bool haveName() const;
    std::string getName() const;
    bool haveTXPower() const;
    int8_t getTXPower() const;
    size_t getServiceUUIDCount() const;
    ble_uuid_any_t getServiceUUID(size_t i) const;
    size_t getServiceDataCount() const;
    ble_uuid_any_t getServiceDataUUID(size_t i) const;
    std::string getServiceData(size_t i) const;
    bool haveManufacturerData() const;
    std::string getManufacturerData() const;
    bool getIBeaconCrc(uint16_t &out) const;
    bool passes(const struct AdvFilter &f) const;

   private:
    template <typename F>
    void each(F fn) const;
    ble_addr_t addr;
    int8_t rssi;
    uint8_t eventType;
    const uint8_t *data;
    uint8_t len;
};

// pf scan whitelist (ble_allow), matched on advert content, never on MAC:
//   tile | ibeacon | uuid:XXXX | mfg:XXXX | all
// ESPHome hands addresses over as a uint64 with the first byte on air (the MSB) at bits 40..47;
// NimBLE keeps them little-endian in val[]. Bluedroid's address type codes match NimBLE's.
inline ble_addr_t addrFromUint64(uint64_t v, uint8_t type) {
    ble_addr_t a{};
    a.type = type;
    for (int i = 0; i < 6; i++) a.val[i] = (v >> (8 * i)) & 0xFF;
    return a;
}

struct AdvFilter {
    static constexpr size_t kMax = 8;
    bool all = true;
    bool tile = false;
    bool ibeacon = false;
    uint8_t nUuid = 0, nMfg = 0;
    uint16_t uuid[kMax] = {};
    uint16_t mfg[kMax] = {};
    static AdvFilter parse(const std::string &s, int *bad = nullptr);
    std::string toString() const;
};

std::string uuidStr(const ble_uuid_any_t &u);
std::string addrStr(const ble_addr_t &a);
inline bool uuidEq(const ble_uuid_any_t &a, const ble_uuid_any_t &b) { return ble_uuid_cmp(&a.u, &b.u) == 0; }
inline bool addrEq(const ble_addr_t &a, const ble_addr_t &b) { return memcmp(a.val, b.val, 6) == 0; }
ble_uuid_any_t uuid16(uint16_t v);
ble_uuid_any_t uuid128(uint32_t first, uint16_t second, uint16_t third, uint64_t fourth);

}  // namespace Ble
