# ESPectre Wi-Fi CSI motion detector (GPL-3.0-only), vendored for ESPresense's CsiMotion module.
# Upstream: https://github.com/francescopace/espectre (commit 8d2a89c). See README.md here.
# Only the lightweight detector and what it needs; the capture side lives in main/CsiMotion.cpp.
idf_component_register(SRCS "core/base_detector.cpp"
                            "core/espectre_log.cpp"
                            "core/filtered_turbulence_ring.cpp"
                            "core/filters.cpp"
                            "core/lightweight_detector.cpp"
                            "core/temporal_csi_sampler.cpp"
                            "runtime/csi_payload_normalizer.cpp"
                            "runtime/csi_ping_filter.cpp"
                       INCLUDE_DIRS "." "core" "runtime"
                       REQUIRES esp_timer esp_wifi lwip)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-parameter)
