// Host check of the fingerprint pipeline as the component drives it: raw iBeacon adverts in,
// through the ble_allow filter and BleFingerprintCollection, out as the device report JSON that
// the component publishes to espresense/devices/<id>/<room_id>.
#include <ArduinoJson.h>

#include <cstdio>
#include <string>
#include <unistd.h>

#include "Ble.h"
#include "BleFingerprint.h"
#include "BleFingerprintCollection.h"
#include "esp_timer.h"

static int fails = 0, checks = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        checks++;                                                        \
        if (!(c)) { fails++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } \
    } while (0)

int main() {
    using namespace BleFingerprintCollection;
    Setup();
    std::string cmd = "max_distance", val = "16";
    CHECK(Command(cmd, val));
    ApplyConfig();

    // iBeacon e5ca1ade-f007-ba11-0000-000000000000 major 0x1234 minor 0x5678, tx -59
    const uint8_t ib[] = {0x02, 0x01, 0x06, 0x1A, 0xFF, 0x4C, 0x00, 0x02, 0x15, 0xE5, 0xCA, 0x1A, 0xDE,
                          0xF0, 0x07, 0xBA, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                          0x12, 0x34, 0x56, 0x78, 0xC5};
    auto filter = Ble::AdvFilter::parse("tile ibeacon");
    ble_addr_t a = Ble::addrFromUint64(0x7A1122334455ULL, BLE_ADDR_RANDOM);
    for (int i = 0; i < 20; i++) {
        Ble::Advert adv(a, -70, 0, ib, sizeof ib);
        CHECK(adv.passes(filter));
        Seen(&adv);
        fakeNowUs() += 200000;  // 200 ms apart
    }
    CHECK(Size(false) == 1);

    // Each id reports in its own time slot of the wall-clock skip_ms window (5 s), so poll.
    int reports = 0;
    for (int tries = 0; tries < 60 && reports == 0; tries++) {
        size_t cursor = 0;
        while (auto lease = AcquireNext(cursor, false)) {
            auto *f = lease.fingerprint;
            CHECK(f->getId() == "iBeacon:e5ca1ade-f007-ba11-0000-000000000000-4660-22136");
            JsonDocument doc;
            JsonObject obj = doc.to<JsonObject>();
            if (f->report(&obj)) {
                reports++;
                std::string s;
                serializeJson(doc, s);
                printf("report %s\n", s.c_str());
                JsonDocument back;  // numbers go out pre-formatted (serialized()), so read them back
                CHECK(!deserializeJson(back, s));
                CHECK(back["id"].as<std::string>() == f->getId());
                // rssi@1m -59, rssi -70, absorption 2.7: 10^(11/27) = 2.56 m
                CHECK(back["distance"].as<float>() > 2.5f && back["distance"].as<float>() < 2.6f);
                CHECK(back["rssi@1m"].as<int>() == -59);
            }
            Release(lease);
        }
        if (reports == 0) usleep(100000);
    }
    CHECK(reports == 1);

    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
