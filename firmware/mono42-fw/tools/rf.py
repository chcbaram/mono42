#!/usr/bin/env python3
"""무선 모듈 (nRF52840) 확인 · 굽기 (35-5) — CDC 1 패킷. 보드가 SWD 로 굽는다 (프로브 없이).

  python3 tools/rf.py info                 모듈 상태 · 판
  python3 tools/rf.py flash [파일.bin]     굽기. 파일이 없으면 ../mono42-rf-nrf52 의 빌드 결과
  python3 tools/rf.py flash --unlock       보호가 걸린 모듈이면 전체를 지워 풀고 굽는다 (패드 등록도 사라진다)

이미지는 플래시 0 부터의 .bin 이다. 다른 4 KB 페이지만 쓴다. 다 보낸 뒤에는 선이 빠져도 보드가 끝까지 굽는다.
"""
import argparse
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cmdproto import *   # noqa: E402,F403
from dev import open_ch  # noqa: E402

BIN = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../mono42-rf-nrf52/build/mono42-rf-nrf52/zephyr/zephyr.bin")


def req(ch, cmd, data=b"", timeout=3.0):
  p = ch.request(cmd, data, timeout)
  if p["err"]:
    hint = " — 보호가 걸려 있다. --unlock 으로 전체를 지우고 구울 수 있다" if p["err"] == 0x0071 else ""
    sys.exit(f"\n실패: cmd 0x{cmd:04X} {err_str(p['err'])}{hint}")
  return p["data"]


def info(ch):
  st, _, proto, chip, caps, mac, ver = struct.unpack(RF_MOD_FMT, req(ch, RF_FW_CMD_INFO))
  return dict(state=RF_MOD_STATE[st], proto=proto, chip=chip, caps=caps, mac=mac.hex(":").upper(), version=ver.split(b"\0")[0].decode())


def show(i):
  if i["state"] == "ready":
    print(f"module    : {i['version']}, chip {i['chip']}, proto {i['proto']}, caps 0x{i['caps']:X}, {i['mac']}")
  else:
    print(f"module    : {i['state']}")


def flash(ch, args):
  path = args.file or BIN
  try:
    img = open(path, "rb").read()
  except OSError as e:
    sys.exit(f"이미지를 열지 못했다: {e}")
  show(info(ch))
  print(f"image     : {os.path.normpath(path)}, {len(img)} B, crc {crc32(img):08X}")

  t0 = time.time()
  n  = parse_dev_info(req(ch, DEV_CMD_INFO))["max_data"] - 4
  req(ch, RF_FW_CMD_BEGIN, struct.pack(RF_BEGIN_FMT, len(img), crc32(img), RF_CHIP_NRF52840, RF_FW_FLAG_UNLOCK if args.unlock else 0))
  for ofs in range(0, len(img), n):
    req(ch, RF_FW_CMD_DATA, struct.pack("<I", ofs) + img[ofs:ofs + n])
  t1 = time.time()
  req(ch, RF_FW_CMD_END, timeout=10.0)
  while True:
    phase, pct, err, pages, written, ms = struct.unpack(RF_STAT_FMT, req(ch, RF_FW_CMD_STAT))
    name = RF_FW_PHASE[phase]
    print(f"\r{name:10s}: {pct:3d} %", end="", flush=True)
    if name in ("done", "fail"):
      break
    if time.time() - t1 > 120:
      sys.exit("\n실패: 시간 초과")
    ch.poll(0.1)
  print()
  if err:
    sys.exit(f"실패: {err_str(err)}")
  print(f"flash OK  : {written} of {pages} pages, send {t1 - t0:.2f} s + write {ms / 1000:.2f} s, total {time.time() - t0:.2f} s")
  show(info(ch))


def main():
  ap = argparse.ArgumentParser(description="무선 모듈 확인 · 굽기 (35-5)")
  ap.add_argument("--port")
  sub = ap.add_subparsers(dest="cmd", required=True)
  sub.add_parser("info")
  f = sub.add_parser("flash")
  f.add_argument("file", nargs="?")
  f.add_argument("--unlock", action="store_true")
  args  = ap.parse_args()
  ch, _ = open_ch(args)
  if args.cmd == "info":
    show(info(ch))
  else:
    flash(ch, args)


if __name__ == "__main__":
  main()
