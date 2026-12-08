#include "ChipInfo.h"

#include <cstdio>

#include "esp_chip_info.h"
#include "esp_flash.h"
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32
#include "esp_efuse.h"
#include "soc/efuse_defs.h"
#endif

namespace ChipInfo {
namespace {
std::string model = "ESP32";
std::string hardware;

const char* flashVendor(uint8_t mfr) {
    switch (mfr) {
        case 0x20: return "XMC";  // XMC on Espressif modules (shares the ID with Micron/ST)
        case 0xC8: return "GigaDevice";
        case 0xEF: return "Winbond";
        case 0x68: return "Boya";
        case 0x5E: return "Zbit";
        case 0x85: return "Puya";
        case 0xC2: return "Macronix";
        case 0x1C: return "EON";
        case 0x9D: return "ISSI";
        case 0x0B: return "XTX";
        case 0xA1: return "Fudan";
        case 0xBA: return "Zetta";
        case 0xE0: return "Paragon";
        case 0xD8: return "Zetta/ESMT";
        default: return "unknown";
    }
}

std::string packageName(const esp_chip_info_t& info) {
#if CONFIG_IDF_TARGET_ESP32
    // Same names Arduino's ESP.getChipModel() gives, so v4 and v5 nodes line up.
    bool v3 = info.revision >= 300;
    switch (esp_efuse_get_pkg_ver()) {
        case EFUSE_RD_CHIP_VER_PKG_ESP32D0WDQ6: return v3 ? "ESP32-D0WDQ6-V3" : "ESP32-D0WDQ6";
        case EFUSE_RD_CHIP_VER_PKG_ESP32D0WDQ5: return v3 ? "ESP32-D0WD-V3" : "ESP32-D0WD";
        case EFUSE_RD_CHIP_VER_PKG_ESP32D2WDQ5: return "ESP32-D2WD";
        case EFUSE_RD_CHIP_VER_PKG_ESP32U4WDH: return "ESP32-U4WDH";
        case EFUSE_RD_CHIP_VER_PKG_ESP32PICOD4: return "ESP32-PICO-D4";
        case EFUSE_RD_CHIP_VER_PKG_ESP32PICOV302: return "ESP32-PICO-V3-02";
        case EFUSE_RD_CHIP_VER_PKG_ESP32D0WDR2V3: return "ESP32-D0WDR2-V3";
        default: {
            char b[24];
            snprintf(b, sizeof b, "ESP32-pkg%u", (unsigned)esp_efuse_get_pkg_ver());
            return b;
        }
    }
#else
    switch (info.model) {
        case CHIP_ESP32S2: return "ESP32-S2";
        case CHIP_ESP32S3: return "ESP32-S3";
        case CHIP_ESP32C3: return "ESP32-C3";
        case CHIP_ESP32C6: return "ESP32-C6";
        case CHIP_ESP32H2: return "ESP32-H2";
        default: return "ESP32";
    }
#endif
}
}  // namespace

void Init() {
    esp_chip_info_t info;
    esp_chip_info(&info);
    model = packageName(info);

    uint32_t id = 0, size = 0;
    char b[96];
    bool haveId = esp_flash_read_id(nullptr, &id) == ESP_OK;
    esp_flash_get_size(nullptr, &size);
    if (haveId)
        snprintf(b, sizeof b, "rev v%u.%u, flash %s %luMB (%06lx)", info.revision / 100, info.revision % 100,
                 flashVendor((id >> 16) & 0xFF), (unsigned long)(size >> 20), (unsigned long)id);
    else
        snprintf(b, sizeof b, "rev v%u.%u, flash %luMB", info.revision / 100, info.revision % 100, (unsigned long)(size >> 20));
    hardware = b;
    printf("chip: %s, %s\n", model.c_str(), hardware.c_str());
}

const std::string& Model() { return model; }
const std::string& Hardware() { return hardware; }
}  // namespace ChipInfo
