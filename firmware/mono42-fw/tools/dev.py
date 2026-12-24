#!/usr/bin/env python3
"""장치 공통 명령 (60) 확인 도구 — CDC 1 패킷으로 DEV_INFO · PING · 이벤트.

  python3 tools/dev.py info            DEV_INFO 를 받아 푼다
  python3 tools/dev.py hw              DEV_HW (66) 모델 · 판 · 부품
  python3 tools/dev.py hw-set MODEL REV [--serial S]   공장 설정 쓰기 (66). MODEL 0 = 지우기
  python3 tools/dev.py ping [-n 5]     PING 을 1 초마다 (런처 studio 아이콘이 켜진다)
  python3 tools/dev.py listen [-t 30]  PING 을 보내며 EVENT · LOG 를 찍는다 (studio 흉내)
  python3 tools/dev.py nocmd           모르는 0x01xx 명령에 ERR_CMD_NO_CMD 가 오는지

포트는 보드 CDC 1 을 찾아 쓴다 (--port 로 지정, --port ble 은 무선 — ble_transport.py). studio 가 CDC 1 을 쥐고 있으면 열리지 않는다.
"""
import argparse
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cmdproto import *   # noqa: E402,F403
from download import find_data_port, PID_APP   # noqa: E402

import serial   # noqa: E402


def open_ch(args, on_event=None, on_log=None):
  if args.port == "ble":                               # 무선 (67). 끝날 때 끊어야 기기가 바로 다시 광고한다
    import atexit
    from ble_transport import BleTransport
    t = BleTransport()
    atexit.register(t.close)
    return CmdChannel(t, on_log=on_log, on_event=on_event), "ble"
  port = args.port or find_data_port((PID_APP,))
  if port is None:
    sys.exit("보드 CDC 1 을 찾지 못했다 (앱이 돌고 있는가)")
  try:
    ser = serial.Serial(port, 115200, timeout=0.05, exclusive=True)   # 다른 도구 (studio) 와 겹치면 바로 실패
  except serial.SerialException as e:
    sys.exit(f"{port} 를 열지 못했다 — studio 가 쥐고 있을 수 있음 ({e})")
  ser.dtr = True
  return CmdChannel(SerialTransport(ser), on_log=on_log, on_event=on_event), port


def cmd_info(args):
  ch, port = open_ch(args)
  t0 = time.time()
  p  = ch.request(DEV_CMD_INFO)
  ms = (time.time() - t0) * 1000
  if p["err"]:
    sys.exit(f"DEV_INFO 오류 {err_str(p['err'])}")
  i = parse_dev_info(p["data"])
  print(f"port      : {port}, {len(p['data'])} B, {ms:.1f} ms")
  print(f"proto     : {i['proto']}, flags 0x{i['flags']:08X} ({flags_str(i['flags'])})")
  print(f"uid       : {i['uid']}")
  src = DEV_HW_REV_SRC[i['hw_rev_src']] if i['hw_rev_src'] < len(DEV_HW_REV_SRC) else "?"
  print(f"model     : {i['model']} {i['version']}, id 0x{i['model_id']:04X} rev {i['hw_rev']} ({src}) serial '{i['serial']}'")
  print(f"runtime   : {i['runtime_rev']}, api {i['api']}, {i['screen_w']}x{i['screen_h']} {i['fps']} fps, "
        f"lua heap {i['lua_heap_kb']} KB (sram {i['lua_sram_kb']})")
  print(f"games     : {i['game_count']} (builtin {i['game_builtin']}), running '{i['cur_game']}'")
  print(f"sd        : {i['sd_free_kb'] // 1024} / {i['sd_total_kb'] // 1024} MB free")
  print(f"lfs       : {i['lfs_free_kb']} / {i['lfs_total_kb']} KB free")
  print(f"asset     : ver {i['asset_ver']} crc {i['asset_crc']:08X}")
  print(f"battery   : {'-' if i['battery'] == 0xFF else str(i['battery']) + ' %'}")
  print(f"uptime    : {i['uptime_ms'] / 1000:.1f} s, max data {i['max_data']} B")


def print_event(p):
  e = parse_event(p)
  extra = " ".join(f"{k}={v!r}" for k, v in e.items() if k not in ("code", "name"))
  print(f"{time.strftime('%H:%M:%S')} EVENT {e['name']} {extra}", flush=True)


def cmd_ping(args):
  ch, port = open_ch(args, on_event=print_event)
  for n in range(args.n):
    t0 = time.time()
    p  = ch.request(DEV_CMD_PING)
    r  = parse_ping(p["data"])
    print(f"ping {n + 1}: {(time.time() - t0) * 1000:.1f} ms, flags {flags_str(r['flags'])}, "
          f"uptime {r['uptime_ms'] / 1000:.1f} s, event seq {r['event_seq']}", flush=True)
    ch.poll(max(0.0, 1.0 - (time.time() - t0)))


def cmd_listen(args):
  ch, port = open_ch(args, on_event=print_event,
                     on_log=(lambda s: print(f"LOG {s}", end="", flush=True)) if args.log else None)
  print(f"listen {port} for {args.t} s (PING every 1 s)")
  t_end = time.time() + args.t
  seq   = None
  while time.time() < t_end:
    t0 = time.time()
    r  = parse_ping(ch.request(DEV_CMD_PING)["data"])
    seq = r["event_seq"]
    ch.poll(max(0.0, 1.0 - (time.time() - t0)))
  print(f"done, event seq {seq}")


def cmd_hw(args):
  ch, port = open_ch(args)
  p = ch.request(DEV_CMD_HW)
  if p["err"]:
    sys.exit(f"DEV_HW 오류 {err_str(p['err'])} (66 전 펌웨어?)")
  h = parse_dev_hw(p["data"])
  src = DEV_HW_REV_SRC[h["hw_rev_src"]] if h["hw_rev_src"] < len(DEV_HW_REV_SRC) else "?"
  print(f"port      : {port}, {len(p['data'])} B, ver {h['ver']}")
  print(f"model     : {h['model']} id 0x{h['model_id']:04X} rev {h['hw_rev']} ({src})")
  for x in h["parts"]:
    print(f"  {x['kind_str']:<9} chip {x['chip']:2d} {x['name']:<14} {x['state_str']:<8} attr {x['attr']}")


def cmd_hw_set(args):
  ch, port = open_ch(args)
  data = struct.pack(DEV_HW_SET_FMT, DEV_HW_SET_MAGIC, args.model, args.rev, 0, args.serial.encode()[:23],
                     int(time.time()))
  p = ch.request(DEV_CMD_HW_SET, data)
  what = "clear" if args.model == 0 else f"model 0x{args.model:04X} rev {args.rev} serial '{args.serial}'"
  print(f"hw-set {what}: {'OK' if p['err'] == 0 else err_str(p['err'])}")
  if p["err"]:
    sys.exit(1)


def cmd_nocmd(args):
  ch, _ = open_ch(args)
  for c in (0x01FE, 0x01FF):
    p = ch.request(c)
    print(f"cmd 0x{c:04X}: err {err_str(p['err'])}, {len(p['data'])} B")


def main():
  ap = argparse.ArgumentParser(description="MONO42 장치 공통 명령 (60)")
  ap.add_argument("--port")
  sub = ap.add_subparsers(dest="what", required=True)
  sub.add_parser("info")
  sub.add_parser("hw")
  s = sub.add_parser("hw-set"); s.add_argument("model", type=lambda x: int(x, 0)); s.add_argument("rev", type=int)
  s.add_argument("--serial", default="")
  s = sub.add_parser("ping");   s.add_argument("-n", type=int, default=5)
  s = sub.add_parser("listen"); s.add_argument("-t", type=float, default=30); s.add_argument("--log", action="store_true")
  sub.add_parser("nocmd")
  args = ap.parse_args()
  {"info": cmd_info, "hw": cmd_hw, "hw-set": cmd_hw_set, "ping": cmd_ping, "listen": cmd_listen, "nocmd": cmd_nocmd}[args.what](args)


if __name__ == "__main__":
  main()
