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

DEV_MODE_BOOT = 0
DEV_MODE_APP  = 1

ERR_STR = {
  0x000A: "WRONG_CMD", 0x000C: "FLASH_ERASE", 0x000D: "WRONG_RANGE", 0x000E: "FLASH_WRITE",
  0x0010: "INVALID_FW", 0x0011: "FW_CRC", 0x0012: "JUMP_TO_FW", 0x0014: "TAG_SIZE",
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

  def __init__(self, transport, on_log=None):
    self.t      = transport
    self.on_log = on_log          # LOG 패킷 글자를 받을 함수 (없으면 버린다)
    self.buf    = b""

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

  def request(self, cmd, data=b"", timeout=3.0):
    self.t.write(build(cmd, data))

    t0 = time.time()
    while time.time() - t0 < timeout:
      self.buf += self.t.read(2048)
      while True:
        p = self._next_packet()
        if p is None:
          break
        if p["type"] == PKT_TYPE_LOG:
          if self.on_log:
            self.on_log(p["data"].decode("utf-8", "replace"))
          continue
        if p["type"] == PKT_TYPE_RESP and p["cmd"] == cmd:
          return p
    raise TimeoutError(f"cmd 0x{cmd:04X} 응답 없음")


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
