#!/usr/bin/env python3
"""Fake ESP-SDR S3 on a pty, for testing the reader without hardware.
Noise floor ~20 dB, a busy Wi-Fi network on ch 6, BLE bursts on 2480."""
import os, pty, random, struct, sys, time, tty, zlib

master, slave = pty.openpty()
tty.setraw(slave)
link = sys.argv[1] if len(sys.argv) > 1 else "/tmp/fake_espsdr"
if os.path.lexists(link):
    os.unlink(link)
os.symlink(os.ttyname(slave), link)
print("fake S3 on", link, flush=True)
f = os.fdopen(master, "r+b", buffering=0)
freq, seq, idx = 2412, 0, 0

def send(b):
    os.write(master, b)

def frame(n, fs):
    global seq, idx
    df = fs / n / 1e6
    codes = bytearray(n)
    wifi_on = random.random() < 0.4
    ble_on = random.random() < 0.15
    for k in range(n):
        off = (k if k < n // 2 else k - n) * df
        fr = freq + off
        c = 40 + random.randint(-3, 3)
        if wifi_on and 2427 <= fr <= 2447:
            c += 40
        if ble_on and 2479 <= fr <= 2481:
            c += 30
        if abs(off) > 17:          # analog filter roll-off
            c -= 30
        codes[k] = max(0, min(255, c))
    hdr = b"SPC1" + struct.pack("<IQIHBBHBB", seq, idx, n, 8, 0, 0, 0, n.bit_length() - 1, 2)
    body = hdr + bytes(codes)
    seq += 1; idx += n * 8
    return body + struct.pack("<I", zlib.crc32(body))

buf = b""
while True:
    buf += os.read(master, 4096)
    while b"\n" in buf:
        line, buf = buf.split(b"\n", 1)
        line = line.decode().strip()
        if not line:
            continue
        p = line.split()
        if p[0] == "SYNC": send((line + "\n").encode())
        elif line == "RELEASE": send(b"OK\n")
        elif line == "INFO": send(b"S3SDR 6 burst 16380\n")
        elif line == "CAPS": send(b"CAPS SPEC SPECN SPECCAPS SPECSTAT RXLIMITS DCT GPIO TUNEEXT\n")
        elif line == "TRANSPORT?": send(b"TRANSPORT USB 0\n")
        elif line == "LIMITS?": send(b'LIMITS {"gain":[0,70,1],"bandwidth":[13,69,1,40],"rates":[80000000,40000000,16000000],"bits":[8,10]}\n')
        elif line == "SPECINFO?": send(b'SPECINFO {"continuous":true,"transports":["USB"],"profiles":[[40000000,1,1024,5,9],[80000000,0,1024,14,16]]}\n')
        elif p[0] in ("GAIN", "BANDWIDTH"): send(b"OK\n")
        elif p[0] == "FREQ": freq = int(p[1]); send(b"OK\n")
        elif p[0] == "SPEC":
            ms, rate, n = int(p[1]), int(p[5]), int(p[6])
            fs = {0: 80000000, 1: 40000000, 6: 16000000}[rate]
            send(f"SPEC {n} {fs} 8 {freq}\n".encode())
            nframes = max(1, ms // 4)
            for _ in range(nframes):
                send(frame(n, fs))
            send(f"SPECEND 0 0 0 0 {ms*1000} 0 0 {nframes} 0 0 {nframes*8} 0\n".encode())
        else:
            send(b"ERR cmd\n")
