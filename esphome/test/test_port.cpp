// Host checks for the ESPHome port's own code: the address conversion from ESPHome's raw
// adverts, the ble_allow packet filter on raw bytes, the NimBLE uuid shim, and the PSA-based Tile
// HMAC (checked against OpenSSL's HMAC-SHA256).
#include <openssl/hmac.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "Ble.h"
#include "TileResolver.h"

static int fails = 0, checks = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        checks++;                                                        \
        if (!(c)) { fails++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } \
    } while (0)

static Ble::Advert advert(const uint8_t *d, uint8_t n) {
    static ble_addr_t a = Ble::addrFromUint64(0xAABBCCDDEEFFULL, BLE_ADDR_RANDOM);
    return Ble::Advert(a, -70, 0, d, n);
}

int main() {
    // ESPHome's uint64 (first byte on air at the top) -> NimBLE little-endian val[]
    ble_addr_t a = Ble::addrFromUint64(0xAABBCCDDEEFFULL, BLE_ADDR_RANDOM);
    CHECK(a.val[0] == 0xFF && a.val[5] == 0xAA);
    CHECK(a.type == BLE_ADDR_RANDOM);
    CHECK(Ble::addrStr(a) == "aa:bb:cc:dd:ee:ff");  // as the firmware prints it

    // iBeacon: flags + Apple mfg data 4C 00 02 15 <uuid16> <major> <minor> <tx>
    const uint8_t ibeacon[] = {0x02, 0x01, 0x06, 0x1A, 0xFF, 0x4C, 0x00, 0x02, 0x15, 0xE5, 0xCA, 0x1A, 0xDE,
                               0xF0, 0x07, 0xBA, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                               0x12, 0x34, 0x56, 0x78, 0xC5};
    // Tile: 16-bit service data FEED
    const uint8_t tile[] = {0x02, 0x01, 0x06, 0x03, 0x03, 0xED, 0xFE, 0x0B, 0x16, 0xED, 0xFE,
                            0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09};
    // Apple Continuity (nearby info), which the default whitelist drops
    const uint8_t continuity[] = {0x02, 0x01, 0x1A, 0x0A, 0xFF, 0x4C, 0x00, 0x10, 0x05, 0x01, 0x18, 0x00, 0x00, 0x00};
    // Battery service (180F) in a complete 16-bit list
    const uint8_t battery[] = {0x02, 0x01, 0x06, 0x03, 0x03, 0x0F, 0x18};

    auto def = Ble::AdvFilter::parse("tile ibeacon");
    CHECK(!def.all && def.tile && def.ibeacon);
    CHECK(advert(ibeacon, sizeof ibeacon).passes(def));
    CHECK(advert(tile, sizeof tile).passes(def));
    CHECK(!advert(continuity, sizeof continuity).passes(def));
    CHECK(!advert(battery, sizeof battery).passes(def));

    auto all = Ble::AdvFilter::parse("all");
    CHECK(all.all);
    CHECK(advert(continuity, sizeof continuity).passes(all));
    CHECK(all.toString().empty());

    auto uuid = Ble::AdvFilter::parse("uuid:180f");
    CHECK(advert(battery, sizeof battery).passes(uuid));
    CHECK(!advert(tile, sizeof tile).passes(uuid));

    auto mfg = Ble::AdvFilter::parse("mfg:004c");
    CHECK(advert(continuity, sizeof continuity).passes(mfg));

    uint16_t crc = 0;
    CHECK(advert(ibeacon, sizeof ibeacon).getIBeaconCrc(crc));

    // uuid shim, formatted as NimBLE's ble_uuid_to_str
    ble_uuid_any_t u16{};
    const uint8_t b16[] = {0x0F, 0x18};
    CHECK(ble_uuid_init_from_buf(&u16, b16, 2) == 0);
    CHECK(Ble::uuidStr(u16) == "0x180f");
    ble_uuid_any_t u128{};
    uint8_t b128[16];
    for (int i = 0; i < 16; i++) b128[i] = (uint8_t) i;  // little-endian on air
    CHECK(ble_uuid_init_from_buf(&u128, b128, 16) == 0);
    CHECK(Ble::uuidStr(u128) == "0f0e0d0c-0b0a-0908-0706-050403020100");

    // Tile privateId = HMAC-SHA256(seed, pad32(uint32_le ctr))[:8]
    uint8_t seed[16];
    for (int i = 0; i < 16; i++) seed[i] = (uint8_t) (0xA0 + i);
    for (uint32_t ctr : {0u, 1u, 4320u, 8640u, 0xDEADBEEFu}) {
        uint8_t got[8], msg[32] = {0}, want[32];
        unsigned int wl = 0;
        TileResolver::HmacMbedtls(seed, ctr, got);
        msg[0] = ctr & 0xff;
        msg[1] = (ctr >> 8) & 0xff;
        msg[2] = (ctr >> 16) & 0xff;
        msg[3] = (ctr >> 24) & 0xff;
        HMAC(EVP_sha256(), seed, 16, msg, 32, want, &wl);
        CHECK(wl == 32 && memcmp(got, want, 8) == 0);
    }

    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
