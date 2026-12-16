#!/usr/bin/env python3
"""
lcd_shot.py — 보드의 LCD 화면을 PNG 로 가져온다 (31)

  python3 tools/lcd_shot.py [out.png] [--scale 2] [--port /dev/cu.usbmodemXXX1]

  CLI `st7305 shot` 의 출력 (패널 버퍼 · RLE · base64 · CRC32) 을 받아 화면 방향 400x300 으로 돌린다.
  baram-term 이 포트를 쥐고 있으면 baram-ctl 로, 아니면 포트를 직접 연다 (pyserial).
  표준 라이브러리만으로 PNG 를 쓴다.
"""
import argparse
import base64
import re
import shutil
import struct
import subprocess
import sys
import time
import zlib

VID, PID = 0xCAFE, 0x4D42       # hw_def.h HW_USB_VID · PID
CMD = "st7305 shot"


def read_ctl(port):
    """baram-term 을 거쳐. 우리 보드를 쥔 창이 없으면 None"""
    if not shutil.which("baram-ctl"):
        return None
    sel = ["--port", port] if port else ["--match", f"{VID:04X}:{PID:04X}"]
    st = subprocess.run(["baram-ctl", *sel, "status"], capture_output=True, text=True)
    if st.returncode == 5:
        sys.exit("baram-term 창이 여럿이거나 맞는 것이 없다 — --port 로 고른다\n" + st.stderr)
    if st.returncode != 0 or "connected: yes" not in st.stdout:
        return None
    r = subprocess.run(["baram-ctl", *sel, "send", CMD, "--until", r"^SHOT (END|FAIL)", "--timeout", "10"],
                       capture_output=True, text=True)
    return r.stdout


def read_serial(port):
    try:
        import serial
        from serial.tools import list_ports
    except ImportError:
        sys.exit("pyserial 이 없다 (pip3 install pyserial)")
    if port is None:
        ports = sorted(p.device for p in list_ports.comports() if (p.vid, p.pid) == (VID, PID))
        ports = [p.replace("/dev/tty.", "/dev/cu.") for p in ports]
        if not ports:
            sys.exit("MONO42 포트가 없다")
        port = ports[0]         # CDC 0 = CLI
    with serial.Serial(port, 115200, timeout=0.2) as s:
        time.sleep(0.2)
        s.reset_input_buffer()
        s.write((CMD + "\r").encode())
        buf, end = b"", time.time() + 10
        while time.time() < end and not re.search(rb"^SHOT (END|FAIL)", buf, re.M):
            buf += s.read(4096)
    return buf.decode("ascii", "replace")


def decode(text):
    text = re.sub(r"\x1b\[[0-9;?]*[A-Za-z]", "", text).replace("\r", "")
    m = re.search(r"SHOT BEGIN (\d+) (\d+) raw (\d+) enc (\d+) crc ([0-9A-F]{8}) inv ([01])\n(.*?)SHOT END", text, re.S)
    if not m:
        sys.exit("캡처를 받지 못했다:\n" + text[-500:])
    w, h, raw_len, enc_len = (int(m[i]) for i in range(1, 5))
    enc = base64.b64decode("".join(l[1:] for l in m[7].split("\n") if l.startswith(":")))
    if len(enc) != enc_len:
        sys.exit(f"빠진 글자가 있다: {len(enc)} / {enc_len} 바이트")

    raw, i = bytearray(), 0
    while i < len(enc):
        t = enc[i]
        if t < 0x80:
            raw += enc[i + 1:i + 2 + t]
            i += 2 + t
        else:
            raw += bytes([enc[i + 1]]) * (t - 0x7E)
            i += 2
    if len(raw) != raw_len or zlib.crc32(raw) != int(m[5], 16):
        sys.exit(f"CRC 가 다르다 ({len(raw)} / {raw_len} 바이트)")
    return w, h, raw, m[6] == "1", enc_len


def to_png(path, pw, ph, raw, inv, scale):
    """패널 (px, py) → 화면 (x = 399 - py, y = px). 8 비트 회색 PNG"""
    sw, sh = ph, pw
    rows = []
    for y in range(sh):
        row = bytearray()
        for x in range(sw):
            py = ph - 1 - x
            bit = (0x40 if py & 1 else 0x80) >> (2 * (y & 3))
            black = bool(raw[(py // 2) * (pw // 4) + y // 4] & bit) != inv
            row += (b"\x00" if black else b"\xff") * scale
        rows += [b"\x00" + bytes(row)] * scale

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", sw * scale, sh * scale, 8, 0, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b""))


def main():
    ap = argparse.ArgumentParser(description="MONO42 LCD 캡처")
    ap.add_argument("out", nargs="?", default="lcd.png")
    ap.add_argument("--scale", type=int, default=2)
    ap.add_argument("--port")
    a = ap.parse_args()

    t0 = time.time()
    text = read_ctl(a.port)
    via = "baram-term"
    if text is None:
        text, via = read_serial(a.port), "serial"
    w, h, raw, inv, enc_len = decode(text)
    to_png(a.out, w, h, raw, inv, a.scale)
    print(f"{a.out}: {h}x{w} x{a.scale}, {enc_len} B, {via}, {time.time() - t0:.1f} s")


if __name__ == "__main__":
    main()
