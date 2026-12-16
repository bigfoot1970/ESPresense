// ESPHome port: advertisement parser, scan whitelist and uuid helpers from ESPresense's Ble.cpp,
// plus the small part of NimBLE's ble_uuid.c it relied on.
#include "Ble.h"
#include "IBeacon.h"
#include "esp_crc.h"

#include <cctype>
#include <cstdio>
#include <cstring>

#include "util.h"

int ble_uuid_cmp(const ble_uuid_t *a, const ble_uuid_t *b) {
    if (a->type != b->type) return a->type - b->type;
    const auto *ua = reinterpret_cast<const ble_uuid_any_t *>(a);
    const auto *ub = reinterpret_cast<const ble_uuid_any_t *>(b);
    switch (a->type) {
        case BLE_UUID_TYPE_16: return (int)ua->u16.value - (int)ub->u16.value;
        case BLE_UUID_TYPE_32: return ua->u32.value == ub->u32.value ? 0 : (ua->u32.value < ub->u32.value ? -1 : 1);
        case BLE_UUID_TYPE_128: return memcmp(ua->u128.value, ub->u128.value, 16);
    }
    return -1;
}

int ble_uuid_init_from_buf(ble_uuid_any_t *u, const void *buf, size_t len) {
    const uint8_t *b = static_cast<const uint8_t *>(buf);
    switch (len) {
        case 2: u->u16.u.type = BLE_UUID_TYPE_16; u->u16.value = b[0] | (b[1] << 8); return 0;
        case 4: u->u32.u.type = BLE_UUID_TYPE_32; u->u32.value = b[0] | (b[1] << 8) | (b[2] << 16) | ((uint32_t)b[3] << 24); return 0;
        case 16: u->u128.u.type = BLE_UUID_TYPE_128; memcpy(u->u128.value, b, 16); return 0;
    }
    return -1;
}

// Same text as NimBLE's ble_uuid_to_str: 0x%04x, 0x%08x, or the dashed 128-bit form.
char *ble_uuid_to_str(const ble_uuid_t *uuid, char *dst) {
    const auto *u = reinterpret_cast<const ble_uuid_any_t *>(uuid);
    switch (uuid->type) {
        case BLE_UUID_TYPE_16: snprintf(dst, BLE_UUID_STR_LEN, "0x%04x", u->u16.value); break;
        case BLE_UUID_TYPE_32: snprintf(dst, BLE_UUID_STR_LEN, "0x%08lx", (unsigned long)u->u32.value); break;
        case BLE_UUID_TYPE_128: {
            const uint8_t *v = u->u128.value;
            snprintf(dst, BLE_UUID_STR_LEN, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                     v[15], v[14], v[13], v[12], v[11], v[10], v[9], v[8], v[7], v[6], v[5], v[4], v[3], v[2], v[1], v[0]);
            break;
        }
        default: dst[0] = 0;
    }
    return dst;
}

namespace Ble {

// --- advertisement parsing -----------------------------------------------------------------------

template <typename F>
void Advert::each(F fn) const {
    size_t i = 0;
    while (i + 1 < len) {
        uint8_t l = data[i];
        if (l == 0 || i + 1 + l > len) break;
        if (fn(data[i + 1], data + i + 2, (size_t)l - 1)) return;
        i += 1 + l;
    }
}

bool Advert::haveName() const {
    bool r = false;
    each([&](uint8_t t, const uint8_t*, size_t) { return r = (t == BLE_HS_ADV_TYPE_COMP_NAME || t == BLE_HS_ADV_TYPE_INCOMP_NAME); });
    return r;
}

std::string Advert::getName() const {
    std::string r;
    each([&](uint8_t t, const uint8_t* d, size_t l) {
        if (t != BLE_HS_ADV_TYPE_COMP_NAME && t != BLE_HS_ADV_TYPE_INCOMP_NAME) return false;
        r.assign((const char*)d, l);
        return true;
    });
    return r;
}

bool Advert::haveTXPower() const {
    bool r = false;
    each([&](uint8_t t, const uint8_t*, size_t l) { return r = (t == BLE_HS_ADV_TYPE_TX_PWR_LVL && l >= 1); });
    return r;
}

int8_t Advert::getTXPower() const {
    int8_t r = 0;
    each([&](uint8_t t, const uint8_t* d, size_t l) {
        if (t != BLE_HS_ADV_TYPE_TX_PWR_LVL || l < 1) return false;
        r = (int8_t)d[0];
        return true;
    });
    return r;
}

static size_t uuidWidth(uint8_t t) {
    switch (t) {
        case BLE_HS_ADV_TYPE_INCOMP_UUIDS16: case BLE_HS_ADV_TYPE_COMP_UUIDS16: return 2;
        case BLE_HS_ADV_TYPE_INCOMP_UUIDS32: case BLE_HS_ADV_TYPE_COMP_UUIDS32: return 4;
        case BLE_HS_ADV_TYPE_INCOMP_UUIDS128: case BLE_HS_ADV_TYPE_COMP_UUIDS128: return 16;
    }
    return 0;
}

static size_t svcDataWidth(uint8_t t) {
    switch (t) {
        case BLE_HS_ADV_TYPE_SVC_DATA_UUID16: return 2;
        case BLE_HS_ADV_TYPE_SVC_DATA_UUID32: return 4;
        case BLE_HS_ADV_TYPE_SVC_DATA_UUID128: return 16;
    }
    return 0;
}

static ble_uuid_any_t uuidFrom(const uint8_t* d, size_t w) {
    ble_uuid_any_t u = {};
    ble_uuid_init_from_buf(&u, d, w);
    return u;
}

size_t Advert::getServiceUUIDCount() const {
    size_t n = 0;
    each([&](uint8_t t, const uint8_t*, size_t l) {
        size_t w = uuidWidth(t);
        if (w) n += l / w;
        return false;
    });
    return n;
}

ble_uuid_any_t Advert::getServiceUUID(size_t idx) const {
    ble_uuid_any_t r = {};
    size_t n = 0;
    each([&](uint8_t t, const uint8_t* d, size_t l) {
        size_t w = uuidWidth(t);
        if (!w) return false;
        for (size_t o = 0; o + w <= l; o += w, n++)
            if (n == idx) {
                r = uuidFrom(d + o, w);
                return true;
            }
        return false;
    });
    return r;
}

size_t Advert::getServiceDataCount() const {
    size_t n = 0;
    each([&](uint8_t t, const uint8_t*, size_t l) {
        size_t w = svcDataWidth(t);
        if (w && l >= w) n++;
        return false;
    });
    return n;
}

ble_uuid_any_t Advert::getServiceDataUUID(size_t idx) const {
    ble_uuid_any_t r = {};
    size_t n = 0;
    each([&](uint8_t t, const uint8_t* d, size_t l) {
        size_t w = svcDataWidth(t);
        if (!w || l < w) return false;
        if (n++ != idx) return false;
        r = uuidFrom(d, w);
        return true;
    });
    return r;
}

std::string Advert::getServiceData(size_t idx) const {
    std::string r;
    size_t n = 0;
    each([&](uint8_t t, const uint8_t* d, size_t l) {
        size_t w = svcDataWidth(t);
        if (!w || l < w) return false;
        if (n++ != idx) return false;
        r.assign((const char*)d + w, l - w);
        return true;
    });
    return r;
}

bool Advert::haveManufacturerData() const {
    bool r = false;
    each([&](uint8_t t, const uint8_t*, size_t) { return r = (t == BLE_HS_ADV_TYPE_MFG_DATA); });
    return r;
}

bool Advert::getIBeaconCrc(uint16_t& out) const {
    bool r = false;
    each([&](uint8_t t, const uint8_t* d, size_t l) {
        if (t != BLE_HS_ADV_TYPE_MFG_DATA) return false;
        uint8_t uuid[16];
        if ((r = iBeaconUuid(d, l, uuid))) out = esp_crc16_le(0, uuid, 16);
        return true;
    });
    return r;
}

bool Advert::passes(const AdvFilter& f) const {
    if (f.all) return true;
    bool keep = false;
    auto uuidOk = [&](uint16_t u) {
        if (f.tile && (u == 0xFEED || u == 0xFEEC)) return true;
        for (uint8_t i = 0; i < f.nUuid; i++)
            if (f.uuid[i] == u) return true;
        return false;
    };
    each([&](uint8_t t, const uint8_t* d, size_t l) {
        if (t == BLE_HS_ADV_TYPE_MFG_DATA && l >= 2) {
            uint16_t company = d[0] | (d[1] << 8);
            if (f.ibeacon && l >= 25 && company == 0x004C && d[2] == 0x02 && d[3] == 0x15) keep = true;
            for (uint8_t i = 0; i < f.nMfg && !keep; i++)
                if (f.mfg[i] == company) keep = true;
        } else if (t == BLE_HS_ADV_TYPE_INCOMP_UUIDS16 || t == BLE_HS_ADV_TYPE_COMP_UUIDS16) {
            for (size_t o = 0; o + 2 <= l && !keep; o += 2) keep = uuidOk(d[o] | (d[o + 1] << 8));
        } else if (t == BLE_HS_ADV_TYPE_SVC_DATA_UUID16 && l >= 2) {
            keep = uuidOk(d[0] | (d[1] << 8));
        }
        return keep;
    });
    return keep;
}

static bool parseHex16(const std::string& s, uint16_t& out) {
    if (s.empty() || s.size() > 4) return false;
    unsigned v = 0;
    for (char c : s) {
        v <<= 4;
        if (c >= '0' && c <= '9') v |= c - '0';
        else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
        else return false;
    }
    out = (uint16_t)v;
    return true;
}

AdvFilter AdvFilter::parse(const std::string& s, int* bad) {
    AdvFilter f;
    int nBad = 0;
    bool any = false;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == ',' || s[i] == '\t' || s[i] == ';')) i++;
        size_t j = i;
        while (j < s.size() && s[j] != ' ' && s[j] != ',' && s[j] != '\t' && s[j] != ';') j++;
        if (j == i) break;
        std::string tok = s.substr(i, j - i);
        for (auto& c : tok) c = (char)tolower((unsigned char)c);
        i = j;
        uint16_t v;
        if (tok == "all") {
            return AdvFilter{};  // filter off
        } else if (tok == "tile") {
            f.tile = any = true;
        } else if (tok == "ibeacon") {
            f.ibeacon = any = true;
        } else if (tok.rfind("uuid:", 0) == 0 && parseHex16(tok.substr(5), v) && f.nUuid < kMax) {
            f.uuid[f.nUuid++] = v;
            any = true;
        } else if (tok.rfind("mfg:", 0) == 0 && parseHex16(tok.substr(4), v) && f.nMfg < kMax) {
            f.mfg[f.nMfg++] = v;
            any = true;
        } else {
            nBad++;
        }
    }
    f.all = !any;
    if (bad) *bad = nBad;
    return f;
}

std::string AdvFilter::toString() const {
    if (all) return "";
    std::string r;
    char b[12];
    auto add = [&](const char* t) { if (!r.empty()) r += ' '; r += t; };
    if (tile) add("tile");
    if (ibeacon) add("ibeacon");
    for (uint8_t i = 0; i < nUuid; i++) { snprintf(b, sizeof b, "uuid:%04x", uuid[i]); add(b); }
    for (uint8_t i = 0; i < nMfg; i++) { snprintf(b, sizeof b, "mfg:%04x", mfg[i]); add(b); }
    return r;
}

std::string Advert::getManufacturerData() const {
    std::string r;
    each([&](uint8_t t, const uint8_t* d, size_t l) {
        if (t != BLE_HS_ADV_TYPE_MFG_DATA) return false;
        r.assign((const char*)d, l);
        return true;
    });
    return r;
}

std::string uuidStr(const ble_uuid_any_t& u) {
    char buf[BLE_UUID_STR_LEN];
    return ble_uuid_to_str(&u.u, buf);
}

std::string addrStr(const ble_addr_t& a) {
    return Sprintf("%02x:%02x:%02x:%02x:%02x:%02x", a.val[5], a.val[4], a.val[3], a.val[2], a.val[1], a.val[0]);
}

ble_uuid_any_t uuid16(uint16_t v) {
    ble_uuid_any_t u = {};
    u.u16.u.type = BLE_UUID_TYPE_16;
    u.u16.value = v;
    return u;
}

ble_uuid_any_t uuid128(uint32_t first, uint16_t second, uint16_t third, uint64_t fourth) {
    ble_uuid_any_t u = {};
    u.u128.u.type = BLE_UUID_TYPE_128;
    memcpy(u.u128.value + 12, &first, 4);
    memcpy(u.u128.value + 10, &second, 2);
    memcpy(u.u128.value + 8, &third, 2);
    memcpy(u.u128.value, &fourth, 8);
    return u;
}

}  // namespace Ble
