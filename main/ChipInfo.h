#pragma once

#include <string>

// chip: silicon and flash identity for the HA device registry, so nodes can be compared by
// hardware batch. Call Init() once at boot (reads the flash JEDEC ID while nothing else runs).
namespace ChipInfo {
void Init();
// Package name as Arduino reports it, e.g. "ESP32-D0WD-V3", "ESP32-D0WDQ6", "ESP32-PICO-D4".
const std::string& Model();
// e.g. "rev v3.1, flash XMC 4MB (204016)"
const std::string& Hardware();
}  // namespace ChipInfo
