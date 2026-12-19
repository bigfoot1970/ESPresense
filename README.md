# ESP-SDR 2.4 GHz noise monitor (ESP32-S3)

Stock ESPARGOS/esp-sdr firmware (GPL-3, commit 3ab3b65, Nov 16 2026), built with
ESP-IDF 25fe69f as pinned upstream. No firmware changes needed: the S3's `SPEC`
command gives on-chip FFT spectra over native USB.

## How it measures
- 40 MS/s, 1024-bin FFT (~39 kHz/bin), 3 tunes (2408/2438/2468 MHz), using
  LO +/-15 MHz of each -> ~2393-2483 MHz, ~1.5 s per sweep, published every 30 s.
- Fixed gain (mid of the chip's range) so numbers compare over time.
- Per Wi-Fi ch 1-13 (20 MHz), BLE adv 37/38/39 (2 MHz), whole band:
  floor = 10th percentile, median, avg (linear mean), peak, busy % =
  share of 0.5 MHz x frame samples >10 dB over the band floor.
- Units: relative dB (0.5 dB steps, not dBm).

## Files
- firmware/esp-sdr-esp32s3-3ab3b65-factory.bin: flash at 0x0 (bootloader+table+app)
- firmware/esp-sdr-esp32s3-3ab3b65-app.bin: app only, at 0x10000
- reader/: Python reader + Dockerfile (pyserial, paho-mqtt)
- docker-compose.yml: host network, mosquitto 127.0.0.1:1883 (anonymous)
- 99-espsdr-modemmanager-ignore.rules: ModemManager is active on the server and
  can reset Espressif USB devices; install as root.
- ha/dashboard-view.yaml: spectrum (apexcharts), channel table, 24 h history.
- test/fake_s3.py: pty fake of the S3 for testing without hardware.

## Bring-up
1. Flash factory.bin at 0x0 (web.esphome.io, esptool, or upstream browser installer).
2. Plug the S3's native USB port (GPIO19/20, often labelled USB, not UART/COM)
   into the server. `ls -l /dev/serial/by-id/` shows it.
3. Install the udev rule (root), then re-plug.
4. Copy this folder to ~claude-ops/esp-sdr-monitor, set ESPSDR_DEV in .env to the
   by-id path, `sudo docker compose up -d --build`.
5. Check: 22+ sensor.espsdr_* entities appear via MQTT discovery.
6. Sanity: the channel your busiest AP uses should show the highest busy %.
   If it shows mirrored (ch 1 <-> 11 swapped), MIRROR=1 is now the default (verified). If floor sits
   at 0 dB, raise GAIN; if band avg pins high or peak ~127 dB, lower it.

## Test (no hardware)
    mosquitto -p 18830 -d
    python3 test/fake_s3.py /tmp/fake_espsdr &
    SERIAL_PORT=/tmp/fake_espsdr MQTT_PORT=18830 PUBLISH_S=8 python3 reader/espsdr_noise.py

## Source
Firmware is unmodified ESPARGOS/esp-sdr (GPL-3.0-or-later), commit 3ab3b65bb62f2d9427ee33c2c3b627427e729294,
built with ESP-IDF 25fe69f946311abdaf9ad56591f25fedbc20ac98 (sdkconfig.defaults.esp32s3).
Source: https://github.com/ESPARGOS/esp-sdr
