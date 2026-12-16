/*
 * ESPectre - CSI ping-reply filter (trimmed for ESPresense)
 *
 * Accepts only CSI from the gateway's ICMP Echo Replies to this station's own
 * pings, and drops 802.11 retransmissions of a frame already seen. Derived from
 * ESPectre's runtime/esp_idf/csi_frame_identity.cpp (internal ping mode), with
 * the external-host, DNS and ESP-NOW paths removed.
 *
 * Original author: Francesco Pace <francesco.pace@gmail.com>
 * SPDX-License-Identifier: GPL-3.0-only
 */
#pragma once

#include <cstddef>
#include <cstdint>

#include "esp_wifi_types.h"

namespace espectre {

struct CsiPingFilterConfig {
  uint8_t local_mac[6]{};
  uint32_t local_ip{0U};    // network byte order
  uint32_t gateway_ip{0U};  // network byte order
  uint16_t icmp_identifier{0U};
};

/** True for an ICMP Echo Reply from the gateway to us, carrying our identifier. */
bool csi_is_own_ping_reply(const wifi_csi_info_t *info, const CsiPingFilterConfig &config);

/** Drops a retry of the frame admitted just before it (same seq, length and source). */
class CsiRetransmissionFilter {
 public:
  bool admit(const wifi_csi_info_t &info);
  void reset() { has_last_frame_ = false; }

 private:
  bool has_last_frame_{false};
  uint16_t last_rx_seq_{0U};
  uint16_t last_length_{0U};
  uint8_t last_source_mac_[6]{};
};

}  // namespace espectre
