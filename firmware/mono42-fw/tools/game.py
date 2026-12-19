#!/usr/bin/env python3
"""게임 명령 (62) — CDC 1 패킷으로 실행 · 멈춤 · 화면 · 버튼 · 통계 · 로그. studio 가 붙일 것의 참조 구현.

  python3 tools/game.py run <id> [--where builtin|sd|flash|ram]   ram 은 id 없이도 (RAM 묶음)
  python3 tools/game.py stop
  python3 tools/game.py shot [out.png] [--scale 2]    지금 화면 (런처 포함) → PNG
  python3 tools/game.py key a [ms]                    누르기 (기본 100 ms). a+up 처럼 같이. ms 0 = 누르고 있기
  python3 tools/game.py key none                      모두 떼기
  python3 tools/game.py stat
  python3 tools/game.py touch <x> <y> [ms]             터치 넣기 (기본 100 ms 탭, 0 = 풀 때까지) · touch off
  python3 tools/game.py tilt <x> <y> <z> [ms]          기울기 넣기 mg (기본 1000 ms, 0 = 풀 때까지) · tilt off
  python3 tools/game.py watch [-t 30] [--stat 1000]   PING 을 보내며 GAME_LOG · GAME_STAT · 이벤트를 찍는다
  python3 tools/game.py input                          기기의 실제 버튼 · 터치 · 기울기 한 번 (63)
  python3 tools/game.py mirror [-t 10] [--fps 30] [--out m.png]   화면 미러를 받아 맞추고, 끝에 SHOT 과 견준다
  python3 tools/game.py input-watch [-t 10] [--ms 33] [--grab] [--changes]   INPUT 이벤트를 받아 찍는다 (PING 을 보내며)
"""
import argparse
import os
import struct
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cmdproto import *   # noqa: E402,F403
from dev import open_ch   # noqa: E402

W, H = 400, 300


def req(ch, cmd, data=b"", timeout=5.0):
  p = ch.request(cmd, data, timeout=timeout)
  if p["err"]:
    sys.exit(f"cmd 0x{cmd:04X}: {err_str(p['err'])}")
  return p


def shot(ch):
  buf = b""
  while len(buf) < GAME_SHOT_BYTES:
    d = req(ch, GAME_CMD_SHOT, struct.pack("<HH", len(buf), 1000))["data"]
    total, off = struct.unpack("<HH", d[:4])
    if off != len(buf):
      sys.exit(f"SHOT offset {off} != {len(buf)}")
    buf += d[4:]
  return buf


def to_png(path, fb, scale):
  rows = []
  for y in range(H):
    row = bytearray()
    for x in range(W):
      black = fb[y * (W // 8) + x // 8] & (0x80 >> (x & 7))
      row += (b"\x00" if black else b"\xff") * scale
    rows += [b"\x00" + bytes(row)] * scale

  def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

  png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W * scale, H * scale, 8, 0, 0, 0, 0))
  png += chunk(b"IDAT", zlib.compress(b"".join(rows), 9)) + chunk(b"IEND", b"")
  open(path, "wb").write(png)


def btn_mask(text):
  if text == "none":
    return 0
  m = 0
  for n in text.split("+"):
    if n not in GAME_BTN:
      sys.exit(f"버튼 이름: {' '.join(GAME_BTN)}")
    m |= 1 << GAME_BTN.index(n)
  return m


def print_stat(s):
  print(f"{s['state']:<5} '{s['id']}' {s['frames']} frames {s['fps_x10'] / 10:.1f} fps, frame avg {s['avg_us'] / 1000:.2f} "
        f"max {s['max_us'] / 1000:.2f} ms, late {s['late']}, heap {s['heap_kb']} KB (sram {s['sram_kb']} psram "
        f"{s['psram_kb']}), snd under {s['snd_under']}, hold 0x{s['hold']:02X}, log drop {s['log_drop']}", flush=True)


def print_input(e, t=""):
  btn = "+".join(n for k, n in enumerate(GAME_BTN) if e["buttons"] >> k & 1) or "-"
  print(f"{t}#{e['seq']:<5} btn {btn:<14} touch {'down' if e['touch'] else 'up  '} {e['touch_x']:4},{e['touch_y']:<4} "
        f"tilt {'OK' if e['tilt_ok'] else '--'} {e['tilt_x']:6} {e['tilt_y']:6} {e['tilt_z']:6} mg"
        f"{'  GRAB' if e['grab'] else ''}", flush=True)


def unpack_bits(d):
  """PackBits (미러 줄): c < 0x80 → 뒤 c+1 B 그대로, c ≥ 0x80 → 뒤 1 B 를 c-0x7E 번"""
  out, i = bytearray(), 0
  while i < len(d):
    c = d[i]; i += 1
    if c < 0x80:
      out += d[i:i + c + 1]; i += c + 1
    else:
      out += bytes([d[i]]) * (c - 0x7E); i += 1
  return bytes(out)


class Mirror:
  def __init__(self):
    self.fb = bytearray(W * H // 8)
    self.frames = self.ends = self.bytes = self.events = 0
    self.full = False
    self.t0 = time.time()

  def on(self, e):
    self.events += 1
    self.bytes += 7 + len(e["rows"])
    raw = unpack_bits(e["rows"])
    if len(raw) != e["n"] * 50:
      print(f"bad mirror chunk y {e['y']} n {e['n']}: {len(raw)} B", flush=True)
      return
    self.fb[e["y"] * 50:(e["y"] + e["n"]) * 50] = raw
    if e["flags"] & 1:
      self.full = True
    if e["flags"] & 2:
      self.ends += 1


mirror = None


def on_event(p):
  e = parse_event(p)
  t = time.strftime("%H:%M:%S")
  if e["name"] == "MIRROR" and mirror is not None:
    mirror.on(e)
    return
  if e["name"] == "GAME_LOG":
    for line in e["text"].splitlines():
      print(f"{t} LOG  {line}", flush=True)
  elif e["name"] == "INPUT":
    print_input(e, f"{t} IN ")
  elif e["name"] == "GAME_STAT":
    print(f"{t} STAT ", end="")
    print_stat(e)
  else:
    extra = " ".join(f"{k}={v!r}" for k, v in e.items() if k not in ("code", "name"))
    print(f"{t} EVENT {e['name']} {extra}", flush=True)


def main():
  ap = argparse.ArgumentParser(description="MONO42 게임 명령 (62)")
  ap.add_argument("--port")
  sub = ap.add_subparsers(dest="what", required=True)
  s = sub.add_parser("run");   s.add_argument("id", nargs="?", default="")
  s.add_argument("--where", choices=("builtin", "sd", "flash", "ram"))
  sub.add_parser("stop")
  s = sub.add_parser("shot");  s.add_argument("out", nargs="?", default="shot.png"); s.add_argument("--scale", type=int, default=2)
  s = sub.add_parser("key");   s.add_argument("btn"); s.add_argument("ms", nargs="?", type=int, default=100)
  sub.add_parser("stat")
  s = sub.add_parser("touch"); s.add_argument("v", nargs="+")
  s = sub.add_parser("tilt");  s.add_argument("v", nargs="+")
  s = sub.add_parser("watch"); s.add_argument("-t", type=float, default=30); s.add_argument("--stat", type=int, default=0)
  sub.add_parser("input")
  s = sub.add_parser("mirror"); s.add_argument("-t", type=float, default=10); s.add_argument("--fps", type=int, default=30)
  s.add_argument("--out", default="")
  s = sub.add_parser("input-watch"); s.add_argument("-t", type=float, default=10); s.add_argument("--ms", type=int, default=33)
  s.add_argument("--grab", action="store_true"); s.add_argument("--changes", action="store_true")
  a = ap.parse_args()
  ch, port = open_ch(a, on_event=on_event)

  if a.what == "run":
    w = b"" if a.where is None else bytes([("builtin", "sd", "flash", "ram").index(a.where)])
    req(ch, GAME_CMD_RUN, a.id.encode() + b"\0" + w)
    print(f"run {a.id} {a.where or ''}")
  elif a.what == "stop":
    t0 = time.time()
    req(ch, GAME_CMD_STOP, timeout=6)
    print(f"stop OK, {(time.time() - t0) * 1000:.0f} ms")
  elif a.what == "shot":
    t0 = time.time()
    fb = shot(ch)
    dt = time.time() - t0
    to_png(a.out, fb, a.scale)
    print(f"{a.out}: {W}x{H}, {len(fb)} B, {dt * 1000:.0f} ms")
  elif a.what == "key":
    m  = btn_mask(a.btn)
    ms = 0 if a.btn == "none" else a.ms
    req(ch, GAME_CMD_KEY, struct.pack("<BH", m, ms))
    print(f"key 0x{m:02X} {ms} ms")
  elif a.what == "stat":
    print_stat(parse_game_stat(req(ch, GAME_CMD_STAT)["data"]))
  elif a.what in ("touch", "tilt"):
    tilt = a.what == "tilt"
    n    = 3 if tilt else 2
    if a.v == ["off"]:
      body = struct.pack("<B", 0) + b"\0" * (2 * n + 2)
      print(f"{a.what} off")
    else:
      v  = [int(x) for x in a.v[:n]]
      ms = int(a.v[n]) if len(a.v) > n else (1000 if tilt else 100)
      body = struct.pack("<B" + "h" * n + "H", 1, *v, ms)
      print(f"{a.what} {v} {ms} ms")
    req(ch, GAME_CMD_TILT if tilt else GAME_CMD_TOUCH, body)
  elif a.what == "mirror":
    global mirror
    mirror = Mirror()
    ch.request(DEV_CMD_PING)
    req(ch, GAME_CMD_MIRROR, struct.pack("<BB", 1, a.fps))
    t_end = time.time() + a.t
    t_sec, e_sec = time.time(), 0
    while time.time() < t_end:
      t0 = time.time()
      ch.request(DEV_CMD_PING)
      ch.poll(max(0.0, 1.0 - (time.time() - t0)))
      print(f"{mirror.ends - e_sec:3d} frames/s, {mirror.bytes / 1024:.0f} KB so far", flush=True)
      e_sec = mirror.ends
    st = parse_mirror_stat(req(ch, GAME_CMD_MIRROR_STAT)["data"])
    req(ch, GAME_CMD_MIRROR, struct.pack("<BB", 0, 0))
    ch.poll(0.2)
    dt = time.time() - mirror.t0
    print(f"PC   : {mirror.ends} frames ({mirror.ends / dt:.1f} fps), {mirror.events} events, "
          f"{mirror.bytes / 1024:.0f} KB ({mirror.bytes / 1024 / dt:.0f} KB/s), full {mirror.full}")
    print(f"dev  : {st}")
    fb = shot(ch)
    same = bytes(fb) == bytes(mirror.fb)
    diff = sum(1 for y in range(H) if fb[y * 50:(y + 1) * 50] != mirror.fb[y * 50:(y + 1) * 50])
    print(f"SHOT : {'same' if same else f'{diff} rows differ'}")
    if a.out:
      to_png(a.out, bytes(mirror.fb), 2)
  elif a.what == "input":
    print_input(parse_input(req(ch, GAME_CMD_INPUT)["data"]))
  elif a.what == "input-watch":
    ch.request(DEV_CMD_PING)                       # PING 이 먼저 (기기는 PING 이 끊기면 이벤트를 끈다)
    req(ch, GAME_CMD_INPUT_EVENT, struct.pack("<HB", a.ms, (1 if a.grab else 0) | (2 if a.changes else 0)))
    t_end = time.time() + a.t
    while time.time() < t_end:
      t0 = time.time()
      ch.request(DEV_CMD_PING)
      ch.poll(max(0.0, 1.0 - (time.time() - t0)))
    req(ch, GAME_CMD_INPUT_EVENT, struct.pack("<HB", 0, 0))
  elif a.what == "watch":
    req(ch, GAME_CMD_STAT_EVENT, struct.pack("<H", a.stat))
    t_end = time.time() + a.t
    while time.time() < t_end:
      t0 = time.time()
      ch.request(DEV_CMD_PING)
      ch.poll(max(0.0, 1.0 - (time.time() - t0)))
    req(ch, GAME_CMD_STAT_EVENT, struct.pack("<H", 0))


if __name__ == "__main__":
  main()
