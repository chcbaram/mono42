"""cmd 패킷 프로토콜 클라이언트 — 부트 · 업데이트 명령 (MONO42 43).

xiao-stm32c5 tools/cmdproto.py 를 가져왔다. 명령 번호 · 응답 구조가 같다.
MONO42 에서 더한 것: FW_CRC (0x000A), TARGET_ASSET (3), crc32, 데이터 최대 4100 B.
펌웨어 쪽 정의: firmware/mono42-*/src/common/hw/include/boot_cmd.h. 표준 라이브러리 + pyserial.

패킷 (little endian)
  STX0(0x02) STX1(0xFD) type cmd_l cmd_h err_l err_h len_l len_h [data...] checksum
  checksum = (~sum(header+data)) + 1
CDC 1 에는 LOG 패킷(type 0x03)이 섞여 온다. 응답을 기다리는 동안 패킷 단위로 풀어 건너뛴다.
"""
import struct
import time
import zlib

STX0, STX1 = 0x02, 0xFD

PKT_TYPE_CMD  = 0x00
PKT_TYPE_RESP = 0x01
PKT_TYPE_EVENT = 0x02
PKT_TYPE_LOG  = 0x03

BOOT_CMD_INFO      = 0x0000
BOOT_CMD_VERSION   = 0x0001
BOOT_CMD_FW_BEGIN  = 0x0002
BOOT_CMD_FW_ERASE  = 0x0003
BOOT_CMD_FW_WRITE  = 0x0004
BOOT_CMD_FW_READ   = 0x0005
BOOT_CMD_FW_END    = 0x0006
BOOT_CMD_FW_VERIFY = 0x0007
BOOT_CMD_FW_UPDATE = 0x0008
BOOT_CMD_FW_JUMP   = 0x0009
BOOT_CMD_FW_CRC    = 0x000A
BOOT_CMD_RESET     = 0x0021

TARGET_FW    = 0
TARGET_BOOT  = 1
TARGET_ASSET = 3

ERR_CMD_NO_CMD = 0x0023

#-- 장치 공통 (60, docs/60-device-protocol.md · 펌웨어 cmd_dev.h)
DEV_CMD_INFO  = 0x0100
DEV_CMD_PING  = 0x0101
DEV_CMD_EVENT = 0x0130

DEV_FLAGS = ("BOOTLOADER", "FW_UPDATE", "FILES", "GAME", "SD_READY", "GAME_RUNNING", "CHARGING", "HOST", "INPUT", "MIRROR", "FLASH_GAMES", "RAM_RUN", "HW_INFO", "BLE", "WIFI", "RF_UPDATE")
DEV_EVT   = {0: "GAME_START", 1: "GAME_END", 2: "SD_IN", 3: "SD_OUT", 4: "LIST_CHANGED", 5: "GAME_LOG", 6: "GAME_STAT", 7: "INPUT", 8: "MIRROR"}
GAME_END_REASON = ("exit", "error", "stop")
DEV_CMD_TIME_SET = 0x0102
DEV_CMD_HW       = 0x0103                         # 66: 모델 · 판 · 부품 목록
DEV_CMD_HW_SET   = 0x0104                         # 66: 공장 설정 쓰기 · 지우기 (model 0)
DEV_HW_SET_MAGIC = 0x4632344D                     # "M42F"
DEV_HW_SET_FMT   = "<IHBB24sI"                    # 36 B

#-- 파일 · 게임 · 저장 (61, docs/61-file-transfer.md · 펌웨어 cmd_file.h)
FILE_CMD_LS, FILE_CMD_CRC = 0x0200, 0x0201
FILE_CMD_PUT_BEGIN, FILE_CMD_PUT_DATA, FILE_CMD_PUT_END, FILE_CMD_PUT_ABORT = 0x0202, 0x0203, 0x0204, 0x0205
FILE_CMD_GET_BEGIN, FILE_CMD_GET_DATA = 0x0206, 0x0207
FILE_CMD_RM, FILE_CMD_MKDIR = 0x0208, 0x0209
FILE_CMD_GAME_LIST, FILE_CMD_GAME_RM, FILE_CMD_GAME_SCAN = 0x0210, 0x0211, 0x0212
FILE_CMD_STORE_INFO = 0x0213          # 플래시 게임 영역 · RAM 묶음 (64)
STORE_INFO_FMT = "<IIIIHIIIB48sI"
GAME_WHERE = ("builtin", "SD", "FLASH", "RAM")
FILE_CMD_SAVE_GET, FILE_CMD_SAVE_PUT, FILE_CMD_SAVE_DEL = 0x0218, 0x0219, 0x021A

#-- 게임 (62, docs/62-game-commands.md · 펌웨어 cmd_game.h)
GAME_CMD_RUN, GAME_CMD_STOP, GAME_CMD_SHOT, GAME_CMD_KEY, GAME_CMD_STAT, GAME_CMD_STAT_EVENT = range(0x0300, 0x0306)
GAME_CMD_TOUCH, GAME_CMD_TILT = 0x0306, 0x0307
GAME_CMD_INPUT, GAME_CMD_INPUT_EVENT = 0x0308, 0x0309   # 컨트롤러 입력 (63)
GAME_CMD_MIRROR, GAME_CMD_MIRROR_STAT = 0x030A, 0x030B  # 화면 미러 (62)
MIRROR_HEAD_FMT = "<HHBB"
MIRROR_STAT_FMT = "<BBHIIIIIHH"
INPUT_FMT = "<HBBhhhhh"
INPUT_SZ  = 14
GAME_SHOT_BYTES = 15000
GAME_BTN = ("up", "down", "left", "right", "a", "b", "start", "select")
GAME_STATE = ("idle", "run", "pause", "error")
GAME_STAT_FMT = "<BBH32sIIIIIHHHHI"
GAME_STAT_SZ  = struct.calcsize(GAME_STAT_FMT)   # 68

#-- 무선 모듈 (35-5, docs/35-ble.md 8절 · 펌웨어 cmd_rf.h)
RF_FW_CMD_INFO, RF_FW_CMD_BEGIN, RF_FW_CMD_DATA, RF_FW_CMD_END, RF_FW_CMD_ABORT, RF_FW_CMD_STAT = range(0x0400, 0x0406)
RF_FW_FLAG_UNLOCK = 1
RF_FW_PHASE   = ("idle", "recv", "write", "boot", "done", "fail")
RF_MOD_STATE  = ("probe", "ready", "none", "swd")
RF_MOD_FMT    = "<BBHHI6s16s"                     # 32 B
RF_BEGIN_FMT  = "<IIHH"
RF_STAT_FMT   = "<BBHHHI"
RF_CHIP_NRF52840 = 12

DEV_MODE_BOOT = 0
DEV_MODE_APP  = 1

ERR_STR = {
  0x000A: "WRONG_CMD", 0x000C: "FLASH_ERASE", 0x000D: "WRONG_RANGE", 0x000E: "FLASH_WRITE",
  0x0010: "INVALID_FW", 0x0011: "FW_CRC", 0x0012: "JUMP_TO_FW", 0x0014: "TAG_SIZE",
  0x0052: "PARAM_RANGE",
  0x0060: "NO_SD", 0x0061: "NOT_FOUND", 0x0062: "EXISTS", 0x0063: "NO_SPACE", 0x0064: "BUILTIN", 0x0065: "GAME_RUNNING",
  0x0066: "CRC", 0x0067: "IO", 0x0068: "BAD_ARG", 0x0069: "NO_MEM", 0x006A: "NOT_EMPTY", 0x006B: "NO_SESSION",
  0x0070: "RF_NO_MODULE", 0x0071: "RF_LOCKED", 0x0072: "RF_BAD_IMAGE", 0x0073: "RF_BUSY", 0x0074: "RF_WRITE", 0x0075: "RF_BOOT",
  0x0078: "CH_BUSY", 0x0079: "USB_ONLY",
  0x0015: "FLASH_READ", 0x0016: "NO_PENDING", 0x0017: "NO_SLOT", 0x0020: "CMD_MAX_LENGTH", 0x0021: "CMD_CHECKSUM", 0x0023: "CMD_NO_CMD",
}


def err_str(err):
  return f"0x{err:04X} ({ERR_STR.get(err, '?')})"


def build(cmd, data=b"", type_=PKT_TYPE_CMD, err=0):
  head = bytes([STX0, STX1, type_]) + struct.pack("<HHH", cmd, err, len(data))
  body = head + data
  return body + bytes([((~sum(body)) + 1) & 0xFF])


#-- 펌웨어 util_core.c 의 utilCalcCRC 와 같다 (CRC-16, poly 0x8005, MSB first, 초기값 0)
def _crc_table():
  table = []
  for i in range(256):
    crc = i << 8
    for _ in range(8):
      crc = ((crc << 1) ^ 0x8005) if (crc & 0x8000) else (crc << 1)
    table.append(crc & 0xFFFF)
  return table

_CRC_TABLE = _crc_table()


def crc32(data):
  """펌웨어 bootCrc32 와 같다 (zlib)."""
  return zlib.crc32(data) & 0xFFFFFFFF


def crc16(data, crc=0):
  for b in data:
    crc = ((crc << 8) ^ _CRC_TABLE[((crc >> 8) ^ b) & 0xFF]) & 0xFFFF
  return crc


class CmdChannel:
  """read(n)/write(b) 만 있으면 되는 전송계층 위의 클라이언트."""

  def __init__(self, transport, on_log=None, on_event=None):
    self.t        = transport
    self.on_log   = on_log        # LOG 패킷 글자를 받을 함수 (없으면 버린다)
    self.on_event = on_event      # EVENT 패킷을 받을 함수 (없으면 버린다)
    self.buf      = b""

  def _side(self, p):
    """응답이 아닌 패킷 (LOG · EVENT) 을 넘긴다. 넘겼으면 True."""
    if p["type"] == PKT_TYPE_LOG:
      if self.on_log:
        self.on_log(p["data"].decode("utf-8", "replace"))
      return True
    if p["type"] == PKT_TYPE_EVENT:
      if self.on_event:
        self.on_event(p)
      return True
    return False

  def poll(self, timeout=0.1):
    """요청 없이 오는 패킷 (LOG · EVENT) 을 timeout 동안 받아 넘긴다."""
    t0 = time.time()
    while time.time() - t0 < timeout:
      self.buf += self.t.read(2048)
      while True:
        p = self._next_packet()
        if p is None:
          break
        self._side(p)

  def _next_packet(self):
    """버퍼에서 완전한 패킷 하나를 꺼낸다. 없으면 None. 체크섬이 틀린 것은 버린다."""
    while True:
      i = self.buf.find(bytes([STX0, STX1]))
      if i < 0:
        self.buf = self.buf[-1:] if self.buf[-1:] == bytes([STX0]) else b""
        return None
      self.buf = self.buf[i:]
      if len(self.buf) < 9:
        return None
      typ, cmd, err, ln = struct.unpack("<BHHH", self.buf[2:9])
      if ln > 4200:
        self.buf = self.buf[2:]
        continue
      if len(self.buf) < 9 + ln + 1:
        return None
      pkt, self.buf = self.buf[:9 + ln + 1], self.buf[9 + ln + 1:]
      if ((~sum(pkt[:-1])) + 1) & 0xFF != pkt[-1]:
        continue
      return {"type": typ, "cmd": cmd, "err": err, "data": pkt[9:-1]}

  def send(self, cmd, data=b""):
    self.t.write(build(cmd, data))

  def wait(self, cmd, timeout=3.0):
    """cmd 의 응답 하나를 기다린다. send 를 여러 번 했으면 온 차례대로 하나씩"""
    t0 = time.time()
    while True:
      p = self._next_packet()
      if p is None:
        if time.time() - t0 >= timeout:
          raise TimeoutError(f"cmd 0x{cmd:04X} 응답 없음")
        self.buf += self.t.read(2048)
        continue
      if self._side(p):
        continue
      if p["type"] == PKT_TYPE_RESP and p["cmd"] == cmd:
        return p

  def request(self, cmd, data=b"", timeout=3.0):
    self.send(cmd, data)
    return self.wait(cmd, timeout)


class SerialTransport:
  def __init__(self, ser):
    self.ser = ser

  def write(self, b):
    self.ser.write(b)
    self.ser.flush()

  def read(self, n):
    # 1 바이트만 기다린 뒤 버퍼에 있는 것을 몰아 읽는다
    first = self.ser.read(1)
    if not first:
      return b""
    n_wait = self.ser.in_waiting
    return first + (self.ser.read(min(n_wait, n)) if n_wait else b"")


#-- 펌웨어 boot_cmd.h 의 boot_info_t 와 바이트 단위로 맞아야 한다 (packed).
INFO_FMT     = "<10I32s32s"
INFO_SZ      = struct.calcsize(INFO_FMT)          # 104
INFO_EXT_FMT = "<5I"
INFO_EXT_SZ  = struct.calcsize(INFO_EXT_FMT)      # 20


def _z(b):
  return b.split(b"\0")[0].decode("ascii", "replace").strip()


def parse_info(d):
  if len(d) < INFO_SZ:
    raise ValueError(f"INFO 응답이 {len(d)} B 다. {INFO_SZ} B 이상이어야 한다")

  f = struct.unpack(INFO_FMT, d[:INFO_SZ])
  out = dict(zip(("magic", "mode", "boot_addr", "boot_size", "firm_addr", "firm_vec_addr",
                  "firm_size", "tag_size", "max_fw_size", "family_id"), f[:10]))
  out["name"]     = _z(f[10])
  out["version"]  = _z(f[11])
  out["mode_str"] = "BOOT" if out["mode"] == DEV_MODE_BOOT else "APP"
  out["cmd_ver"]  = 0
  if len(d) >= INFO_SZ + INFO_EXT_SZ:
    e = struct.unpack(INFO_EXT_FMT, d[INFO_SZ:INFO_SZ + INFO_EXT_SZ])
    out.update(zip(("cmd_ver", "boot2_addr", "data_addr", "data_size", "baud"), e))
  return out


VER_FMT  = "<B3sII32s32s"
VER_SZ   = struct.calcsize(VER_FMT)               # 76
IMG_TYPE = ("NONE", "RAW", "VER", "TAG")


def parse_version(d):
  if len(d) < VER_SZ:
    raise ValueError(f"VERSION 응답이 {len(d)} B 다. {VER_SZ} B 이어야 한다")

  img, _rsv, size, crc, name, ver = struct.unpack(VER_FMT, d[:VER_SZ])
  return dict(img_type=img, img_str=IMG_TYPE[img] if img < len(IMG_TYPE) else "?",
              fw_size=size, fw_crc=crc, name=_z(name), version=_z(ver))


#-- 60 장치 공통: 펌웨어 cmd_dev.h 의 dev_info_t · dev_ping_t 와 맞아야 한다 (packed). 뒤에 더하기만 한다
DEV_INFO_FMT = "<HI8s32s32s16sHHHBBHHII32sIHHHHIIII"
DEV_INFO_SZ  = struct.calcsize(DEV_INFO_FMT)      # 174 (proto 2: flags u32)
DEV_INFO_KEYS = ("proto", "flags", "uid", "model", "version", "runtime_rev", "api", "screen_w", "screen_h",
                 "fps", "battery", "game_count", "game_builtin", "sd_total_kb", "sd_free_kb", "cur_game",
                 "uptime_ms", "max_data", "lua_heap_kb", "lua_sram_kb", "rsv", "lfs_total_kb", "lfs_free_kb",
                 "asset_ver", "asset_crc")
DEV_PING_FMT = "<III"                             # proto 2: flags u32
# 66: dev_info_t 뒤에 붙은 것. 예전 펌웨어 (174 B) 면 없다 → model_id 0
DEV_INFO_EXT_FMT  = "<HBB24s"                     # 178 B 판 (serial 없음) 도 읽는다
DEV_INFO_EXT_KEYS = ("model_id", "hw_rev", "hw_rev_src", "serial")

# 66: DEV_HW — dev_hw_head_t + 항목 [kind u8][len u8][chip u16][state u8][rev u8][attr u32][name\0]
DEV_HW_HEAD_FMT = "<BBHBB32sH"                    # 40 B
DEV_HW_BODY_FMT = "<HBBI"                         # 8 B
DEV_HW_KIND  = {1: "mcu", 2: "display", 3: "touch", 4: "imu", 5: "rtc", 6: "fuel", 7: "audio", 8: "vibrator",
                9: "sd", 10: "psram", 11: "flash", 12: "ble", 13: "wifi"}
DEV_HW_STATE = ("none", "ok", "fail", "unknown")
DEV_HW_REV_SRC = ("default", "pins", "otp", "factory")


def flags_str(f):
  return " ".join(n for i, n in enumerate(DEV_FLAGS) if f & (1 << i)) or "-"


def parse_dev_info(d):
  if len(d) < DEV_INFO_SZ:
    raise ValueError(f"DEV_INFO 응답이 {len(d)} B 다. {DEV_INFO_SZ} B 이상이어야 한다")
  out = dict(zip(DEV_INFO_KEYS, struct.unpack(DEV_INFO_FMT, d[:DEV_INFO_SZ])))
  for k in ("model", "version", "runtime_rev", "cur_game"):
    out[k] = _z(out[k])
  out["uid"] = out["uid"].hex().upper()
  out.update(model_id=0, hw_rev=0, hw_rev_src=0, serial="")
  if len(d) >= DEV_INFO_SZ + 4:
    out.update(zip(DEV_INFO_EXT_KEYS[:3], struct.unpack("<HBB", d[DEV_INFO_SZ:DEV_INFO_SZ + 4])))
  if len(d) >= DEV_INFO_SZ + 28:
    out["serial"] = _z(d[DEV_INFO_SZ + 4:DEV_INFO_SZ + 28])
  return out


def parse_dev_hw(d):
  """DEV_HW 응답. 모르는 kind 도 그대로 두고, 본문이 늘어나도 len 으로 건너뛴다"""
  hs = struct.calcsize(DEV_HW_HEAD_FMT)
  bs = struct.calcsize(DEV_HW_BODY_FMT)
  ver, count, model_id, hw_rev, rev_src, model, _ = struct.unpack(DEV_HW_HEAD_FMT, d[:hs])
  out = dict(ver=ver, model_id=model_id, hw_rev=hw_rev, hw_rev_src=rev_src, model=_z(model), parts=[])
  ofs = hs
  for _ in range(count):
    if ofs + 2 > len(d):
      break
    kind, ln = d[ofs], d[ofs + 1]
    body = d[ofs + 2:ofs + 2 + ln]
    ofs += 2 + ln
    if len(body) < bs:
      continue
    chip, state, rev, attr = struct.unpack(DEV_HW_BODY_FMT, body[:bs])
    out["parts"].append(dict(kind=kind, kind_str=DEV_HW_KIND.get(kind, f"kind{kind}"), chip=chip,
                             state=state, state_str=DEV_HW_STATE[state] if state < 4 else "?",
                             rev=rev, attr=attr, name=_z(body[bs:])))
  return out


def parse_ping(d):
  return dict(zip(("flags", "uptime_ms", "event_seq"), struct.unpack(DEV_PING_FMT, d[:12])))


def parse_event(p):
  """EVENT 패킷 → dict (code, name, ...)."""
  d = p["data"]
  if p["cmd"] != DEV_CMD_EVENT or not d:
    return {"code": -1, "name": f"cmd 0x{p['cmd']:04X}", "raw": d.hex()}
  code = d[0]
  out  = {"code": code, "name": DEV_EVT.get(code, "?")}
  if code in (0, 1):
    out["id"] = _z(d[1:33])
  if code == 1 and len(d) >= 34:
    out["reason"] = GAME_END_REASON[d[33]] if d[33] < len(GAME_END_REASON) else str(d[33])
    out["err"]    = d[34:].decode("utf-8", "replace")
  if code == 5:
    out["text"] = d[1:].decode("utf-8", "replace")
  if code == 6:
    out.update(parse_game_stat(d[1:]))
  if code == 7:
    out.update(parse_input(d[1:]))
  if code == 8:
    out["frame"], out["y"], out["n"], out["flags"] = struct.unpack(MIRROR_HEAD_FMT, d[1:7])
    out["rows"] = d[7:]
  if code == 4 and len(d) >= 7:
    out["gen"], out["count"] = struct.unpack("<IH", d[1:7])
  return out


def parse_store_info(d):
  k = ("flash_total", "flash_free", "flash_max", "block", "flash_games", "stage_max", "ram_max", "ram_used", "ram_loaded",
       "ram_dir", "last_ms")
  out = dict(zip(k, struct.unpack(STORE_INFO_FMT, d[:struct.calcsize(STORE_INFO_FMT)])))
  out["ram_dir"] = _z(out["ram_dir"])
  return out


def store_need(sizes):
  """플래시 한 판에 드는 바이트 (펌웨어 storeNeed 와 같은 식, 64 KB 단위)"""
  al = lambda v, a: (v + a - 1) // a * a
  n = al(96 + 68 * len(sizes), 4096) + sum(al(s + 1, 4) for s in sizes)
  return al(n, 65536)


def parse_mirror_stat(d):
  k = ("mode", "max_fps", "fps", "frames", "rows", "bytes", "drops", "skips", "copy_us", "send_ms")
  return dict(zip(k, struct.unpack(MIRROR_STAT_FMT, d[:struct.calcsize(MIRROR_STAT_FMT)])))


def parse_input(d):
  k = ("seq", "buttons", "flags", "touch_x", "touch_y", "tilt_x", "tilt_y", "tilt_z")
  out = dict(zip(k, struct.unpack(INPUT_FMT, d[:INPUT_SZ])))
  out["touch"] = bool(out["flags"] & 1)
  out["tilt_ok"] = bool(out["flags"] & 2)
  out["grab"] = bool(out["flags"] & 4)
  return out


def parse_game_stat(d):
  k = ("state", "hold", "fps_x10", "id", "frames", "run_ms", "avg_us", "max_us", "late", "heap_kb", "sram_kb",
       "psram_kb", "log_drop", "snd_under")
  out = dict(zip(k, struct.unpack(GAME_STAT_FMT, d[:GAME_STAT_SZ])))
  out["id"]    = _z(out["id"])
  out["state"] = GAME_STATE[out["state"]] if out["state"] < len(GAME_STATE) else str(out["state"])
  return out
