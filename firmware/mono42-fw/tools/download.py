#!/usr/bin/env python3
"""USB CDC 1 로 앱 · 자산 (글꼴) 을 부트로더에 내려받는다 (MONO42 43).

  python3 tools/download.py                 # 앱 + 자산 (바뀐 블록만). 기본: build/src/mono42-fw-app.bin · build/asset/asset.bin
  python3 tools/download.py --app           # 앱만
  python3 tools/download.py --asset         # 자산만
  python3 tools/download.py --info          # INFO · VERSION 만
  python3 tools/download.py --full          # 블록 CRC 를 보지 않고 모두 쓴다
  python3 tools/download.py --no-jump       # 쓰고 부트로더에 머문다
  python3 tools/download.py -v              # 보드의 LOG 패킷도 찍는다

  1. CDC 1 (DATA) 에 INFO. 앱이 돌고 있으면 FW_UPDATE → 앱이 부팅 요청을 남기고 리셋 → 부트로더가 머문다.
     포트가 사라졌다 부트로더 (CAFE:4D43) 로 다시 나타나기를 기다린다
  0. 64 KB 블록마다 FW_CRC 로 견준다 (앱이 돌고 있으면 앱에서). 모두 같으면 리셋 없이 끝낸다
  2. 대상마다: 바뀐 것이 없으면 건너뛴다. 다르면 FW_BEGIN (FW 면 TAG 섹터를 먼저 지운다) →
     바뀐 블록만 FW_ERASE → FW_WRITE 4 KB 씩 (0xFF 뿐인 조각은 건너뛴다). FW 는 TAG 섹터를 맨 마지막에 쓴다
  3. FW_END 의 CRC 를 PC 계산과 비교 → FW_JUMP (리셋 → 부트로더가 TAG 를 보고 점프) → 앱이 다시 보이면 버전 확인

  앱 bin 은 mkapp.py 가 만든 묶음 (TAG 4 KB + 이미지, 0x040000 부터). 자산 bin 은 mkasset.py 의 M42A.
  baram-term 은 CDC 0 (CLI) 을 쥐므로 놓을 필요가 없다.

  xiao-stm32c5 tools/download.py 를 바탕으로 했다 (주 경로 · 슬롯은 뺐다, 블록 비교 · 자산을 더했다). 필요 : pyserial
"""
import argparse
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cmdproto import *   # noqa: E402,F403

try:
  import serial
  import serial.tools.list_ports
except ImportError:
  sys.exit("pyserial 이 필요합니다: pip3 install pyserial")

FW_DIR     = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
DEF_APP    = os.path.join(FW_DIR, "build", "src", "mono42-fw-app.bin")
DEF_ASSET  = os.path.join(FW_DIR, "build", "asset", "asset.bin")
VID        = 0xCAFE
PID_APP    = 0x4D42
PID_BOOT   = 0x4D43
CHUNK      = 4096              # cmd 데이터 최대 4100 B - offset 4 B. 페이지 (256 B) 단위
BLOCK      = 0x10000           # 비교 · 지우기 단위 (64 KB 블록 지우기)
TAG_SIZE   = 0x1000
TAG_MAGIC  = b"M42P"


# 보드가 여러 대면 하나를 골라야 한다: 환경 변수 MONO42_SERIAL (일련번호 앞 몇 글자) · --serial · --port.
# 리셋하면 포트가 사라졌다 다시 나타나므로, 고른 보드의 일련번호를 여기 묶어 두고 다른 보드로 붙지 않게 한다
pin_serial = os.environ.get("MONO42_SERIAL", "").upper()


def board_ports(pids=(PID_APP, PID_BOOT)):
  ports = [p for p in serial.tools.list_ports.comports()
           if p.vid == VID and p.pid in pids and (p.serial_number or "").upper().startswith(pin_serial)]
  return sorted(ports, key=lambda p: p.device)


def pin_board(serial_no=None, port=None):
  global pin_serial
  if port:
    for p in serial.tools.list_ports.comports():
      if p.device == port and p.serial_number:
        pin_serial = p.serial_number.upper()
  elif serial_no:
    pin_serial = serial_no.upper()


def find_data_port(pids=(PID_APP, PID_BOOT)):
  # macOS 는 인터페이스 이름을 주지 않는다. 같은 보드에서 번호가 큰 쪽이 CDC 1 (…1 = CLI, …3 = DATA)
  ports  = board_ports(pids)
  boards = sorted({p.serial_number or "" for p in ports})
  if len(boards) > 1:
    sys.exit("보드가 여러 대다. MONO42_SERIAL=<일련번호 앞부분> 으로 고를 것: " + " · ".join(boards))
  return ports[1].device if len(ports) >= 2 else None


def wait_data_port(pids, timeout):
  t0 = time.time()
  while time.time() - t0 < timeout:
    port = find_data_port(pids)
    if port:
      return port
    time.sleep(0.1)
  return None


class Board:
  def __init__(self, port, verbose):
    self.port    = port
    self.verbose = verbose
    self.ser     = None
    self.ch      = None
    self.log_buf = ""

  def open(self, retry_s=5.0):
    t0 = time.time()
    while True:
      try:
        self.ser = serial.Serial(self.port, 115200, timeout=0.05, exclusive=True)
        break
      except serial.SerialException:
        if time.time() - t0 > retry_s:
          raise
        time.sleep(0.2)
    self.ch = CmdChannel(SerialTransport(self.ser), on_log=self.on_log if self.verbose else None)

  def on_log(self, text):
    self.log_buf += text
    while "\n" in self.log_buf:
      line, self.log_buf = self.log_buf.split("\n", 1)
      if line.strip():
        print("  | " + line)

  def close(self):
    if self.ser:
      self.ser.close()
      self.ser = None

  def request(self, cmd, data=b"", timeout=3.0):
    return self.ch.request(cmd, data, timeout=timeout)

  def request_ok(self, cmd, data=b"", timeout=3.0, what=""):
    r = self.request(cmd, data, timeout=timeout)
    if r["err"]:
      sys.exit(f"{what or hex(cmd)} 실패 err={err_str(r['err'])}")
    return r

  def info(self, timeout=2.0):
    return parse_info(self.request_ok(BOOT_CMD_INFO, timeout=timeout, what="INFO")["data"])


def print_version(b):
  v = parse_version(b.request_ok(BOOT_CMD_VERSION, what="VERSION")["data"])
  if v["img_type"] == 0:
    print("현재 앱   : 없음")
  else:
    print(f"현재 앱   : {v['version']}  [{v['img_str']}] {v['fw_size']} B  crc {v['fw_crc']:08X}")


def enter_boot(b):
  """앱이 돌고 있으면 FW_UPDATE 로 부트로더에 머물게 하고 다시 붙는다."""
  t0 = time.time()
  b.request_ok(BOOT_CMD_FW_UPDATE, what="FW_UPDATE")
  b.close()
  time.sleep(0.3)
  port = wait_data_port((PID_BOOT,), 20.0)
  if not port:
    sys.exit("부트로더 포트 (CAFE:4D43) 가 나타나지 않았다")
  b.port = port
  b.open()
  info = b.info(timeout=3.0)
  print(f"부트로더  : {info['name']} {info['version']}  ({time.time()-t0:.1f}s)")
  if info["mode"] != DEV_MODE_BOOT:
    sys.exit("부트로더로 넘어가지 않았다")
  return info


def changed_blocks(b, name, target, image, full):
  """FW_CRC 로 64 KB 블록마다 견줘 바뀐 블록 오프셋 목록. 앱이 FW_CRC 를 모르면 None.
  BEGIN 앞에서 본다 (BEGIN 은 FW 의 TAG 섹터를 지워 블록 0 이 늘 달라 보인다)."""
  t0 = time.time()
  blocks = []
  for off in range(0, len(image), BLOCK):
    part = image[off:off + BLOCK]
    if not full:
      r = b.request(BOOT_CMD_FW_CRC, struct.pack("<IIB", off, len(part), target), timeout=5.0)
      if r["err"] == ERR_CMD_NO_CMD:
        return None                       # 옛 앱
      if r["err"]:
        sys.exit(f"CRC 실패 err={err_str(r['err'])}")
      if struct.unpack("<I", r["data"][:4])[0] == crc32(part):
        continue
    blocks.append(off)
  n_blk = (len(image) + BLOCK - 1) // BLOCK
  print(f"  {name:<6} 비교 {time.time()-t0:5.2f}s  바뀐 블록 {len(blocks)}/{n_blk}")
  return blocks


def write_target(b, name, target, image, blocks):
  """image 의 바뀐 블록 (blocks) 을 target 에 쓴다. FW 는 TAG 섹터를 맨 마지막에."""
  t_all = time.time()
  b.request_ok(BOOT_CMD_FW_BEGIN, struct.pack("<IB", len(image), target), timeout=5.0, what="BEGIN")

  # 지우고 쓰기. TAG 섹터 (FW 의 0 ~ 4 KB) 는 뒤로 미룬다
  t0 = time.time()
  t_erase = 0.0
  sent = 0
  tag_chunk = None
  for off in blocks:
    t1 = time.time()
    b.request_ok(BOOT_CMD_FW_ERASE, struct.pack("<II", off, BLOCK), timeout=10.0, what="ERASE")
    t_erase += time.time() - t1
    for c in range(off, min(off + BLOCK, len(image)), CHUNK):
      data = image[c:c + CHUNK]
      if target == TARGET_FW and c < TAG_SIZE:
        tag_chunk = (c, data)
        continue
      if data.count(0xFF) == len(data):
        continue                          # 지운 상태 그대로다
      b.request_ok(BOOT_CMD_FW_WRITE, struct.pack("<I", c) + data, timeout=5.0, what=f"WRITE 0x{c:X}")
      sent += len(data)
    print(f"\r  {name:<6} 쓰기 {(blocks.index(off) + 1) * 100 // len(blocks):3d}%", end="", flush=True)
  if target == TARGET_FW:
    # BEGIN 이 TAG 섹터를 지웠다. 블록 0 이 같아 건너뛰었어도 TAG 는 다시 써야 한다
    if tag_chunk is None:
      tag_chunk = (0, image[:TAG_SIZE])
    b.request_ok(BOOT_CMD_FW_WRITE, struct.pack("<I", tag_chunk[0]) + tag_chunk[1], timeout=5.0, what="WRITE TAG")
    sent += len(tag_chunk[1])
  dt = time.time() - t0
  if blocks:
    print(f"\r  {name:<6} 쓰기 {dt:5.2f}s  (지우기 {t_erase:.2f}s, {sent // 1024} KB, {sent / max(dt - t_erase, 1e-3) / 1024:.0f} KB/s)")

  # 확인
  t0 = time.time()
  r = b.request_ok(BOOT_CMD_FW_END, timeout=10.0, what="END")
  size, crc = struct.unpack("<II", r["data"][:8])
  if target == TARGET_FW:
    host = crc32(image[TAG_SIZE:TAG_SIZE + size])
  else:
    host = crc32(image[:size])
  ok = crc == host
  print(f"  {name:<6} 확인 {time.time()-t0:5.2f}s  {size} B  crc {crc:08X} (PC {host:08X}) {'OK' if ok else 'FAIL'}"
        f"  — 합 {time.time()-t_all:.2f}s")
  if not ok:
    sys.exit("CRC 가 다르다")
  return True


def main():
  ap = argparse.ArgumentParser(description="USB CDC 1 로 앱 · 자산 내려받기 (부트로더, 43)")
  ap.add_argument("--app-bin", default=DEF_APP, help="앱 묶음 (TAG + 이미지). 기본: build/src/mono42-fw-app.bin")
  ap.add_argument("--asset-bin", default=DEF_ASSET, help="자산 (M42A). 기본: build/asset/asset.bin")
  ap.add_argument("--app", action="store_true", help="앱만")
  ap.add_argument("--asset", action="store_true", help="자산만")
  ap.add_argument("--full", action="store_true", help="블록 CRC 를 보지 않고 모두 쓴다")
  ap.add_argument("--port", help="CDC 1 포트. 없으면 CAFE:4D42 / 4D43 의 번호가 큰 쪽")
  ap.add_argument("--serial", help="보드 일련번호 (앞 몇 글자). 여러 대가 꽂혀 있을 때")
  ap.add_argument("--info", action="store_true", help="INFO · VERSION 만 보여 준다")
  ap.add_argument("--no-jump", action="store_true", help="쓰고 부트로더에 머문다")
  ap.add_argument("-v", "--verbose", action="store_true", help="보드의 LOG 패킷도 찍는다")
  args = ap.parse_args()

  sys.stdout.reconfigure(line_buffering=True)

  do_app   = args.app or not args.asset
  do_asset = args.asset or not args.app
  jobs = []
  if not args.info:
    if do_app:
      img = open(args.app_bin, "rb").read()
      if img[:4] != TAG_MAGIC:
        sys.exit(f"{args.app_bin} 앞에 TAG (M42P) 가 없다 — mkapp.py 가 만든 -app.bin 이어야 한다")
      jobs.append(("app", TARGET_FW, img))
    if do_asset:
      img = open(args.asset_bin, "rb").read()
      if img[:4] != b"M42A":
        sys.exit(f"{args.asset_bin} 가 M42A 자산이 아니다")
      jobs.append(("asset", TARGET_ASSET, img))

  pin_board(args.serial, args.port)
  port = args.port or find_data_port()
  if not port:
    sys.exit("보드 포트 (CAFE:4D42 / 4D43 DATA) 를 찾지 못했다. --port 로 줄 것")

  b = Board(port, args.verbose)
  b.open()
  try:
    t_all = time.time()
    info = b.info()
    print(f"연결      : {port}  {info['name']} {info['version']}  [{info['mode_str']}]")
    print_version(b)

    if args.info:
      print(f"           boot 0x{info['boot_addr']:08X}  tag 0x{info['firm_addr']:08X}  app 0x{info['firm_vec_addr']:08X}"
            f"  max {info['max_fw_size']//1024} KB  asset 0x{info['data_addr']:08X} {info['data_size']//1024} KB"
            f"  cmd_ver {info['cmd_ver']}")
      return

    # 바뀐 블록을 먼저 고른다 — 앱이 돌고 있으면 앱에서 (FW_CRC). 모두 같으면 리셋하지 않고 끝낸다
    todo = []
    for name, target, img in jobs:
      blocks = changed_blocks(b, name, target, img, args.full)
      if blocks is None:
        todo = None                       # 앱이 FW_CRC 를 모른다 → 부트로더에서 다시 본다
        break
      if blocks:
        todo.append((name, target, img, blocks))
    if todo == []:
      print(f"합계      : {time.time()-t_all:.2f}s (바뀐 것이 없다)")
      return

    if info["mode"] != DEV_MODE_BOOT:
      info = enter_boot(b)
    if todo is None:
      todo = []
      for name, target, img in jobs:
        blocks = changed_blocks(b, name, target, img, args.full)
        if blocks:
          todo.append((name, target, img, blocks))

    for name, target, img, blocks in todo:
      write_target(b, name, target, img, blocks)

    if args.no_jump:
      print(f"합계      : {time.time()-t_all:.2f}s (부트로더에 머문다)")
      return

    t0 = time.time()
    b.request_ok(BOOT_CMD_FW_JUMP, timeout=2.0, what="JUMP")
    b.close()
    time.sleep(0.3)
    port = wait_data_port((PID_APP,), 20.0)
    if not port:
      sys.exit("앱 포트 (CAFE:4D42) 가 나타나지 않았다")
    b.port = port
    b.open()
    info = b.info(timeout=3.0)
    print(f"앱        : {info['name']} {info['version']}  ({time.time()-t0:.1f}s)")
    print(f"합계      : {time.time()-t_all:.2f}s")
  finally:
    b.close()


if __name__ == "__main__":
  main()
