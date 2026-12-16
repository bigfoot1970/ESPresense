# espectre (vendored)

Wi-Fi CSI motion detection from [ESPectre](https://github.com/francescopace/espectre) by
Francesco Pace, copied at commit `8d2a89c52ffa910f41b43b1d18a7ff4d27c225c4`.

- `core/`: unchanged copies of ESPectre's portable detector core (lightweight detector,
  temporal sampler, filters, startup threshold calibration).
- `runtime/csi_payload_normalizer.*`, `runtime/evaluation_cadence.h`: unchanged copies.
- `runtime/csi_ping_filter.*`: ESPectre's `csi_frame_identity.cpp`, cut down to the
  internal-ping path (ICMP Echo Replies from the gateway to this node).

These files are GPL-3.0-only (see `LICENSE` here); ESPresense is AGPL-3.0, which GPLv3
section 13 allows them to be combined with. ESPresense's glue is `main/CsiMotion.cpp`.
