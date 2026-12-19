#!/usr/bin/env python3
"""ESP-SDR 2.4 GHz noise monitor -> Home Assistant (MQTT discovery).

Talks to an ESP32-S3 running stock ESPARGOS/esp-sdr firmware over its native
USB port, sweeps 2.4 GHz with on-chip FFT spectra (SPEC), and publishes
relative per-channel noise figures. Values are relative dB (0.5 dB steps,
uncalibrated); compare them over time, not against dBm.
"""
import json, logging, math, os, signal, sys, time, zlib

import serial
import paho.mqtt.client as mqtt

log = logging.getLogger("espsdr")


def env(name, default, cast=str):
    v = os.environ.get(name)
    return cast(v) if v not in (None, "") else default


CFG = dict(
    port=env("SERIAL_PORT", "/dev/espsdr"),
    mqtt_host=env("MQTT_HOST", "127.0.0.1"),
    mqtt_port=env("MQTT_PORT", 1883, int),
    mqtt_user=env("MQTT_USER", ""),
    mqtt_pass=env("MQTT_PASS", ""),
    prefix=env("TOPIC_PREFIX", "espsdr/noise"),
    disc=env("DISCOVERY_PREFIX", "homeassistant"),
    rate_code=env("RATE_CODE", 1, int),          # 1 = 40 MS/s, 0 = 80, 6 = 16
    nfft=env("FFT_BINS", 1024, int),
    steps=[float(x) for x in env("STEPS_MHZ", "2408,2438,2468").split(",")],
    half_span=env("USABLE_HALF_SPAN_MHZ", 15.0, float),  # use LO +/- this
    dc_skip=env("DC_SKIP_MHZ", 0.3, float),     # ignore LO +/- this (DC fix)
    dwell_ms=env("DWELL_MS", 400, int),
    publish_s=env("PUBLISH_S", 30, int),
    gain=env("GAIN", "mid"),                    # mid | auto | <index>
    bandwidth=env("BANDWIDTH_MHZ", "0"),        # 0 = widest; "" = leave alone
    mirror=env("MIRROR", 0, int),               # 1 = flip spectrum (see README)
    busy_db=env("BUSY_DB", 10.0, float),        # busy = this far over band floor
    grid=0.5, f_lo=2390.0, f_hi=2490.0,
)

WIFI = {ch: 2407.0 + 5 * ch for ch in range(1, 14)}   # 20 MHz each
BLE_ADV = {37: 2402.0, 38: 2426.0, 39: 2480.0}         # 2 MHz each
NCELL = int((CFG["f_hi"] - CFG["f_lo"]) / CFG["grid"])
NHIST = 256                                            # power code 0..255 = 0..127.5 dB


class Lost(Exception):
    pass


# ---------------------------------------------------------------- serial ----
class Radio:
    def __init__(self, path):
        self.s = serial.Serial(port=None, baudrate=2000000, timeout=5)
        self.s.dtr = self.s.rts = False
        self.s.port = path
        self.s.open()

    def close(self):
        try:
            self.s.write(b"RELEASE\n")
        except Exception:
            pass
        self.s.close()

    def exact(self, n):
        buf = bytearray()
        while len(buf) < n:
            chunk = self.s.read(n - len(buf))
            if not chunk:
                raise Lost(f"short read {len(buf)}/{n}")
            buf += chunk
        return bytes(buf)

    def cmd(self, text):
        self.s.write((text + "\n").encode())
        line = self.s.readline().decode("ascii", "replace").strip()
        if not line:
            raise Lost(f"no reply to {text!r}")
        return line

    def sync(self):
        deadline = time.monotonic() + 15
        self.s.timeout = 0.2
        while time.monotonic() < deadline:
            marker = f"SYNC {time.monotonic_ns()}".encode()
            self.s.write(b"\nRELEASE\n" + marker + b"\n")
            end = time.monotonic() + 1
            while time.monotonic() < end:
                if self.s.readline().strip() == marker:
                    self.s.timeout = 5
                    return
        raise Lost("could not sync")

    def spec(self, dwell_ms, prof):
        """Run one SPEC burst; yield lists of power codes (natural FFT order)."""
        fs, rate, n, stride, upf = prof[:5]
        hdr = self.cmd(f"SPEC {dwell_ms} {stride} {upf} 0 {rate} {n}").split()
        if len(hdr) != 5 or hdr[0] != "SPEC" or int(hdr[1]) != n:
            raise Lost(f"bad SPEC start {hdr}")
        while True:
            magic = self.exact(4)
            if magic == b"SPEC":
                end = (magic + self.s.readline()).decode("ascii", "replace").split()
                if len(end) != 13 or end[0] != "SPECEND":
                    raise Lost(f"bad SPECEND {end}")
                if int(end[1]) != 0:
                    log.warning("SPECEND status %s detail %s", end[1], end[2])
                return
            if magic == b"SPS1":
                self.exact(36)
                continue
            if magic != b"SPC1":
                raise Lost(f"lost framing {magic!r}")
            fr = magic + self.exact(n + 28)
            if zlib.crc32(fr[:-4]) != int.from_bytes(fr[-4:], "little"):
                raise Lost("frame CRC")
            if (1 << fr[26]) != n or fr[27] != 2:
                raise Lost("unexpected frame shape")
            yield fr[28:28 + n]


# --------------------------------------------------------------- stats ------
class Window:
    """Per 0.5 MHz cell: histogram of power codes, linear sum, max."""

    def __init__(self):
        self.hist = [[0] * NHIST for _ in range(NCELL)]
        self.lin = [0.0] * NCELL
        self.cnt = [0] * NCELL
        self.mx = [0] * NCELL
        self.frames = 0
        self.sweeps = 0
        self.t0 = time.monotonic()

    _maps = {}
    LIN = [10 ** (c / 20.0) for c in range(NHIST)]   # code = 20*log10(power) -> power

    @classmethod
    def cellmap(cls, lo, n, fs):
        key = (lo, n, fs)
        m = cls._maps.get(key)
        if m is None:
            df = fs / n / 1e6
            hs, dc, grid, flo = CFG["half_span"], CFG["dc_skip"], CFG["grid"], CFG["f_lo"]
            groups = {}
            for k in range(n):
                off = (k if k < n // 2 else k - n) * df
                if CFG["mirror"]:
                    off = -off
                if abs(off) > hs or abs(off) < dc:
                    continue
                cell = int((lo + off - flo) / grid)
                if 0 <= cell < NCELL:
                    groups.setdefault(cell, []).append(k)
            m = cls._maps[key] = list(groups.items())
        return m

    def add(self, lo, codes, fs):
        lin = self.LIN
        for cell, ks in self.cellmap(lo, len(codes), fs):
            vals = [codes[k] for k in ks]
            mean = sum(lin[c] for c in vals) / len(vals)
            code = min(NHIST - 1, max(0, int(round(20 * math.log10(mean)))))
            self.hist[cell][code] += 1
            self.lin[cell] += mean
            self.cnt[cell] += 1
            cmax = max(vals)
            if cmax > self.mx[cell]:
                self.mx[cell] = cmax
        self.frames += 1

    def cells(self, f0, f1):
        a = int((f0 - CFG["f_lo"]) / CFG["grid"])
        b = int(math.ceil((f1 - CFG["f_lo"]) / CFG["grid"]))
        return [i for i in range(max(a, 0), min(b, NCELL)) if self.cnt[i]]

    @staticmethod
    def pct(hist, q):
        total = sum(hist)
        if not total:
            return None
        target, run = q * total, 0
        for code, k in enumerate(hist):
            run += k
            if run >= target:
                return code / 2.0
        return (len(hist) - 1) / 2.0

    def summary(self, f0, f1, floor_ref=None):
        cs = self.cells(f0, f1)
        if not cs:
            return None
        hist = [sum(self.hist[i][c] for i in cs) for c in range(NHIST)]
        n = sum(self.cnt[i] for i in cs)
        lin = sum(self.lin[i] for i in cs) / n
        out = dict(
            floor=self.pct(hist, 0.10),
            median=self.pct(hist, 0.50),
            avg=round(10 * math.log10(lin), 1) if lin > 0 else 0.0,
            peak=max(self.mx[i] for i in cs) / 2.0,
        )
        if floor_ref is not None:
            thr = int((floor_ref + CFG["busy_db"]) * 2)
            busy = sum(hist[c] for c in range(thr + 1, NHIST))
            out["busy"] = round(100.0 * busy / sum(hist), 1)
        return out

    def spectrum(self):
        return [round(10 * math.log10(self.lin[i] / self.cnt[i]), 1) if self.cnt[i] and self.lin[i] > 0 else None
                for i in range(NCELL)]


# ---------------------------------------------------------------- MQTT ------
DEVICE = {"identifiers": ["espsdr_noise_s3"], "name": "ESP-SDR 2.4 GHz monitor",
          "model": "ESP32-S3 + esp-sdr", "manufacturer": "ESPARGOS esp-sdr (DIY)"}


def discovery(client, P, D):
    avail = [{"topic": f"{P}/status"}]

    def sensor(oid, name, tmpl, unit=None, attrs=None, icon=None, diag=False, sc="measurement"):
        cfg = {"name": name, "unique_id": f"espsdr_{oid}", "default_entity_id": f"sensor.espsdr_{oid}",
               "state_topic": f"{P}/state", "value_template": tmpl, "availability": avail,
               "device": DEVICE}
        if unit:
            cfg["unit_of_measurement"] = unit
        if sc:
            cfg["state_class"] = sc
        if attrs:
            cfg["json_attributes_topic"] = f"{P}/state"
            cfg["json_attributes_template"] = attrs
        if icon:
            cfg["icon"] = icon
        if diag:
            cfg["entity_category"] = "diagnostic"
        client.publish(f"{D}/sensor/espsdr_noise/{oid}/config", json.dumps(cfg), retain=True)

    sensor("band_floor", "Band noise floor", "{{ value_json.band.floor }}", "dB",
           "{{ {'median': value_json.band.median, 'avg': value_json.band.avg, 'peak': value_json.band.peak,"
           " 'f_start_mhz': value_json.spectrum_start, 'step_mhz': value_json.spectrum_step,"
           " 'spectrum': value_json.spectrum} | tojson }}", icon="mdi:waveform")
    sensor("band_avg", "Band average power", "{{ value_json.band.avg }}", "dB", icon="mdi:signal")
    sensor("band_busy", "Band busy", "{{ value_json.band.busy }}", "%", icon="mdi:chart-bell-curve")
    for ch in WIFI:
        sensor(f"ch{ch:02d}_floor", f"Wi-Fi ch {ch} noise floor", f"{{{{ value_json.wifi['{ch}'].floor }}}}", "dB",
               f"{{{{ value_json.wifi['{ch}'] | tojson }}}}", icon="mdi:wifi")
        sensor(f"ch{ch:02d}_busy", f"Wi-Fi ch {ch} busy", f"{{{{ value_json.wifi['{ch}'].busy }}}}", "%",
               icon="mdi:wifi-alert")
    for ch in BLE_ADV:
        sensor(f"ble{ch}_busy", f"BLE adv ch {ch} busy", f"{{{{ value_json.ble['{ch}'].busy }}}}", "%",
               f"{{{{ value_json.ble['{ch}'] | tojson }}}}", icon="mdi:bluetooth")
    sensor("sweeps", "Sweeps per window", "{{ value_json.diag.sweeps }}", None,
           "{{ value_json.diag | tojson }}", icon="mdi:radar", diag=True)


# ---------------------------------------------------------------- main ------
def setup_radio(r):
    r.sync()
    info = r.cmd("INFO")
    caps = r.cmd("CAPS").split()
    transport = r.cmd("TRANSPORT?")
    log.info("device %s | %s | caps %s", info, transport, " ".join(caps[1:]))
    if "SPEC" not in caps:
        raise SystemExit("firmware has no SPEC support")
    if not transport.startswith("TRANSPORT USB"):
        raise SystemExit("S3 spectra need the native USB port (the one wired to GPIO19/20), not the UART bridge port")
    limits = {}
    line = r.cmd("LIMITS?")
    if line.startswith("LIMITS "):
        limits = json.loads(line[7:])
    line = r.cmd("SPECINFO?")
    if not line.startswith("SPECINFO "):
        raise SystemExit(f"SPECINFO failed: {line}")
    profiles = json.loads(line[9:])["profiles"]
    prof = next((p for p in profiles if p[1] == CFG["rate_code"] and p[2] == CFG["nfft"]), None)
    if not prof:
        raise SystemExit(f"no SPEC profile for rate {CFG['rate_code']} / {CFG['nfft']} bins: {profiles}")
    g = CFG["gain"]
    if g == "auto":
        gain_cmd, gain_idx = "GAIN HARDWARE", "agc"
    else:
        lo, hi, step = (limits.get("gain") or [0, 60, 1])[:3]
        gain_idx = int(g) if g not in ("mid",) else int(lo + ((hi - lo) // 2 // max(step, 1)) * max(step, 1))
        gain_cmd = f"GAIN MANUAL {gain_idx}"
    rep = r.cmd(gain_cmd)
    if rep.startswith("ERR"):
        log.warning("%s -> %s", gain_cmd, rep)
    if CFG["bandwidth"] != "":
        rep = r.cmd(f"BANDWIDTH {CFG['bandwidth']}")
        if rep.startswith("ERR"):
            log.warning("BANDWIDTH -> %s", rep)
    return dict(info=info, prof=prof, gain=gain_idx, limits=limits)


def build_payload(w, meta):
    band = w.summary(2400.0, 2483.5)
    ref = band["floor"] if band else None
    band = w.summary(2400.0, 2483.5, ref)
    wifi = {str(ch): w.summary(f - 10, f + 10, ref) for ch, f in WIFI.items()}
    ble = {str(ch): w.summary(f - 1, f + 1, ref) for ch, f in BLE_ADV.items()}
    dur = time.monotonic() - w.t0
    return dict(
        band=band, wifi=wifi, ble=ble,
        spectrum_start=CFG["f_lo"], spectrum_step=CFG["grid"], spectrum=w.spectrum(),
        diag=dict(sweeps=w.sweeps, frames=w.frames, window_s=round(dur, 1), gain=meta["gain"],
                  rate_hz=meta["prof"][0], fft_bins=meta["prof"][2], firmware=meta["info"],
                  steps_mhz=CFG["steps"], mirror=CFG["mirror"]),
    )


def main():
    logging.basicConfig(level=env("LOG_LEVEL", "INFO"), format="%(asctime)s %(levelname)s %(message)s")
    P, D = CFG["prefix"], CFG["disc"]
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="espsdr-noise")
    if CFG["mqtt_user"]:
        client.username_pw_set(CFG["mqtt_user"], CFG["mqtt_pass"])
    client.will_set(f"{P}/status", "offline", retain=True)

    def on_connect(c, *_):
        discovery(c, P, D)
        c.subscribe(f"{D}/status")

    def on_message(c, _u, msg):   # HA restarted: resend discovery
        if msg.payload == b"online":
            discovery(c, P, D)

    client.on_connect, client.on_message = on_connect, on_message
    client.connect(CFG["mqtt_host"], CFG["mqtt_port"], 60)
    client.loop_start()

    stop = {"now": False}
    signal.signal(signal.SIGTERM, lambda *_: stop.update(now=True))
    signal.signal(signal.SIGINT, lambda *_: stop.update(now=True))
    backoff = 5
    while not stop["now"]:
        r = None
        try:
            r = Radio(CFG["port"])
            meta = setup_radio(r)
            log.info("profile %s gain %s steps %s", meta["prof"], meta["gain"], CFG["steps"])
            client.publish(f"{P}/status", "online", retain=True)
            backoff = 5
            w = Window()
            while not stop["now"]:
                for lo in CFG["steps"]:
                    rep = r.cmd(f"FREQ {int(round(lo))}")
                    if rep.startswith("ERR"):
                        raise Lost(f"FREQ {lo}: {rep}")
                    for codes in r.spec(CFG["dwell_ms"], meta["prof"]):
                        w.add(round(lo), codes, meta["prof"][0])
                w.sweeps += 1
                if time.monotonic() - w.t0 >= CFG["publish_s"]:
                    client.publish(f"{P}/state", json.dumps(build_payload(w, meta)), retain=True)
                    w = Window()
        except (Lost, serial.SerialException, OSError) as e:
            log.warning("radio: %s; retry in %ss", e, backoff)
            client.publish(f"{P}/status", "offline", retain=True)
            time.sleep(backoff)
            backoff = min(backoff * 2, 120)
        finally:
            if r:
                r.close()
    client.publish(f"{P}/status", "offline", retain=True).wait_for_publish(3)
    client.loop_stop()


if __name__ == "__main__":
    main()
