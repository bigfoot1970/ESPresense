/*
 * ESPectre - CSI ping-reply filter (trimmed for ESPresense)
 *
 * Original author: Francesco Pace <francesco.pace@gmail.com>
 * SPDX-License-Identifier: GPL-3.0-only
 */
#include "csi_ping_filter.h"

#include <algorithm>
#include <cstring>

#include "esp_wifi.h"
#include "lwip/inet.h"

namespace espectre {
namespace {

constexpr size_t kLlcSnapHeaderBytes = 8U;
constexpr size_t kIpv4MinimumHeaderBytes = 20U;
constexpr size_t kIcmpHeaderBytes = 8U;
constexpr size_t kLlcScanBytes = 64U;
constexpr uint16_t kEtherTypeIpv4 = 0x0800U;
constexpr uint8_t kIpProtoIcmp = 1U;
constexpr uint8_t kLlcSnapPrefix[6] = {0xAAU, 0xAAU, 0x03U, 0x00U, 0x00U, 0x00U};

uint16_t read_be16(const uint8_t *data) {
  return static_cast<uint16_t>((static_cast<uint16_t>(data[0]) << 8U) | static_cast<uint16_t>(data[1]));
}

uint32_t read_be32(const uint8_t *data) {
  return (static_cast<uint32_t>(data[0]) << 24U) | (static_cast<uint32_t>(data[1]) << 16U) |
         (static_cast<uint32_t>(data[2]) << 8U) | static_cast<uint32_t>(data[3]);
}

struct ParsedIpv4 {
  const uint8_t *transport{nullptr};
  size_t transport_len{0U};
  uint32_t source{0U};
  uint32_t destination{0U};
  uint8_t protocol{0U};
};

bool parse_ipv4(const uint8_t *payload, size_t payload_len, ParsedIpv4 *out) {
  if (payload == nullptr || payload_len < kLlcSnapHeaderBytes + kIpv4MinimumHeaderBytes) return false;
  if (std::memcmp(payload, kLlcSnapPrefix, sizeof(kLlcSnapPrefix)) != 0 ||
      read_be16(payload + 6U) != kEtherTypeIpv4) return false;
  const uint8_t *ip = payload + kLlcSnapHeaderBytes;
  const size_t available = payload_len - kLlcSnapHeaderBytes;
  if ((ip[0] >> 4U) != 4U) return false;
  const size_t header_len = static_cast<size_t>(ip[0] & 0x0FU) * 4U;
  const size_t total_len = read_be16(ip + 2U);
  if (header_len < kIpv4MinimumHeaderBytes || total_len < header_len || total_len > available) return false;
  if ((read_be16(ip + 6U) & 0x3FFFU) != 0U) return false;  // fragments
  out->source = read_be32(ip + 12U);
  out->destination = read_be32(ip + 16U);
  out->protocol = ip[9U];
  out->transport = ip + header_len;
  out->transport_len = total_len - header_len;
  return true;
}

bool parse_bounded_payload(const wifi_csi_info_t *info, ParsedIpv4 *out) {
  if (info->payload == nullptr || info->payload_len == 0U) return false;
  const auto *payload = reinterpret_cast<const uint8_t *>(info->payload);
  if (parse_ipv4(payload, info->payload_len, out)) return true;
  const size_t limit = std::min<size_t>(info->payload_len, kLlcScanBytes);
  for (size_t offset = 1U; offset + kLlcSnapHeaderBytes <= limit; ++offset) {
    if (std::memcmp(payload + offset, kLlcSnapPrefix, sizeof(kLlcSnapPrefix)) == 0 &&
        parse_ipv4(payload + offset, info->payload_len - offset, out)) return true;
  }
  return false;
}

}  // namespace

bool csi_is_own_ping_reply(const wifi_csi_info_t *info, const CsiPingFilterConfig &config) {
  if (info == nullptr || config.local_ip == 0U || config.gateway_ip == 0U) return false;
  ParsedIpv4 packet;
  if (!parse_bounded_payload(info, &packet)) return false;
  if (std::memcmp(info->dmac, config.local_mac, 6U) != 0) return false;
  return packet.protocol == kIpProtoIcmp && packet.source == ntohl(config.gateway_ip) &&
         packet.destination == ntohl(config.local_ip) && packet.transport_len >= kIcmpHeaderBytes &&
         packet.transport[0] == 0U && packet.transport[1] == 0U &&
         read_be16(packet.transport + 4U) == config.icmp_identifier;
}

bool CsiRetransmissionFilter::admit(const wifi_csi_info_t &info) {
  constexpr uint8_t kFrameControlRetry = 0x08U;
  const bool retry = info.hdr != nullptr && (info.hdr[1] & kFrameControlRetry) != 0U;
  const uint16_t length = info.rx_ctrl.sig_len;
  if (retry && has_last_frame_ && info.rx_seq == last_rx_seq_ && length == last_length_ &&
      std::memcmp(info.mac, last_source_mac_, sizeof(last_source_mac_)) == 0) {
    return false;
  }
  has_last_frame_ = true;
  last_rx_seq_ = info.rx_seq;
  last_length_ = length;
  std::memcpy(last_source_mac_, info.mac, sizeof(last_source_mac_));
  return true;
}

}  // namespace espectre
