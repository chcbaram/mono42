#!/usr/bin/env python3
"""sd_put — PC 의 게임 폴더를 보드 SD 카드 /games/<폴더>/ 에 복사한다 (53, 개발 · 시험용).

CLI 포트 (CDC 0) 의 `storage recv <len> <crc32>` 뒤에 "<경로>\n" + 내용으로 파일 하나씩 보낸다
(CLI 한 줄이 짧아 경로는 명령에 넣지 않는다). 보드가 crc 를 맞춰 보고
storageSave (원자적) 로 쓴다. 정식 파일 주고받기는 61 단계 (CDC 1 패킷) 에서 studio 가 한다.

  python3 tools/sd_put.py ~/hdd/git/mono42-studio/games/molly [더 많은 폴더 …]
  python3 tools/sd_put.py --port /dev/cu.usbmodem1412101 <폴더>

baram-term 이 CLI 포트를 쥐고 있으면 먼저 `baram-ctl release`, 끝나면 `resume`.
건너뛰는 것: '.' 으로 시작하는 것, design.md · CLAUDE.md (studio 의 작업 노트), save.m42 (기기의 저장을 덮지 않는다).
"""
import argparse
import os
import sys
import time
import zlib

try:
  import serial
  import serial.tools.list_ports
except ImportError:
  sys.exit("pyserial 이 필요합니다: pip3 install pyserial")

VID      = 0xCAFE
PID_APP  = 0x4D42
SKIP     = {"design.md", "CLAUDE.md", "save.m42"}


def find_cli_port():
  # macOS 는 인터페이스 이름을 주지 않는다. 같은 보드에서 번호가 작은 쪽이 CDC 0 (CLI)
  ports = sorted([p for p in serial.tools.list_ports.comports() if p.vid == VID and p.pid == PID_APP],
                 key=lambda p: p.device)
  return ports[0].device if ports else None


def read_until(ser, words, timeout):
  buf = b""
  t0  = time.time()
  while time.time() - t0 < timeout:
    buf += ser.read(256)
    for w in words:
      if w in buf:
        return buf.decode("utf-8", "replace")
  return buf.decode("utf-8", "replace")


def put_file(ser, local, remote):
  data = open(local, "rb").read()
  crc  = zlib.crc32(data) & 0xFFFFFFFF
  ser.reset_input_buffer()
  ser.write(f"storage recv {len(data)} {crc:08X}\r".encode())
  r = read_until(ser, [b"ready\n", b"recv fail", b"not ready"], 3.0)
  if "ready\n" not in r or "not ready" in r:
    raise RuntimeError(f"{remote}: {r.strip()}")
  ser.write(remote.encode() + b"\n")
  for k in range(0, len(data), 4096):
    ser.write(data[k:k + 4096])
  r = read_until(ser, [b"recv OK", b"recv fail"], 10.0 + len(data) / 100e3)
  r = r + read_until(ser, [b"\n"], 0.5)
  if "recv OK" not in r:
    raise RuntimeError(f"{remote}: {r.strip()}")


def walk(game_dir):
  for root, dirs, files in os.walk(game_dir):
    dirs[:]  = sorted(d for d in dirs if not d.startswith("."))
    for f in sorted(files):
      if f.startswith(".") or f in SKIP:
        continue
      path = os.path.join(root, f)
      yield path, os.path.relpath(path, game_dir).replace(os.sep, "/")


def main():
  ap = argparse.ArgumentParser(description="copy game folders to board SD /games/")
  ap.add_argument("dirs", nargs="+", help="game folders (cart.json inside)")
  ap.add_argument("--port", help="CLI port (default: first MONO42 app port)")
  a = ap.parse_args()

  port = a.port or find_cli_port()
  if port is None:
    sys.exit("board not found (app running?)")
  ser = serial.Serial(port, 115200, timeout=0.05)
  ser.write(b"\r")
  read_until(ser, [b"cli# "], 0.5)

  total, t0 = 0, time.time()
  for d in a.dirs:
    d = os.path.abspath(os.path.expanduser(d))
    if not os.path.isfile(os.path.join(d, "cart.json")):
      sys.exit(f"{d}: no cart.json")
    name = os.path.basename(d)
    files = list(walk(d))
    size  = sum(os.path.getsize(p) for p, _ in files)
    print(f"{name}: {len(files)} files, {size / 1024:.1f} KB -> /games/{name}/")
    for k, (path, rel) in enumerate(files):
      put_file(ser, path, f"/games/{name}/{rel}")
      print(f"\r  {k + 1}/{len(files)} {rel[:50]:<50}", end="", flush=True)
      total += os.path.getsize(path)
    print()
  dt = time.time() - t0
  print(f"done: {total / 1024:.1f} KB in {dt:.1f} s ({total / 1024 / max(dt, 0.001):.0f} KB/s)")
  print("board: m42 scan  (or re-insert the card)")


if __name__ == "__main__":
  main()
