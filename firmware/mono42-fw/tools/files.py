#!/usr/bin/env python3
"""파일 · 게임 · 저장 명령 (61) — CDC 1 패킷으로 SD 를 다룬다. studio 가 붙일 것의 참조 구현.

  python3 tools/files.py ls [/games]                SD 폴더 보기
  python3 tools/files.py put <로컬 파일> </SD/경로>   파일 하나
  python3 tools/files.py install <게임 폴더> [이름]    /games/<이름>/ 로 — 바뀐 파일만 (CRC), cart.json 은 맨 끝
  python3 tools/files.py get </SD/경로> [로컬]
  python3 tools/files.py rm [-r] </SD/경로>
  python3 tools/files.py mkdir </SD/경로>
  python3 tools/files.py games                      게임 목록 (내장 · SD, 크기, 저장)
  python3 tools/files.py game-rm [--keep-save] <id>
  python3 tools/files.py scan                       목록 다시 읽기
  python3 tools/files.py save-get <id> [로컬]  ·  save-put <id> <로컬>  ·  save-del <id>
  python3 tools/files.py time                       PC 시각으로 RTC 맞추기
  python3 tools/files.py abort-test                 PUT 을 하다 말고 ABORT · 끊김을 시험

install 이 건너뛰는 것 (studio 와 같다): '.' 으로 시작하는 것, *.md (design.md · CLAUDE.md 등), save.m42.
"""
import argparse
import os
import struct
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cmdproto import *   # noqa: E402,F403
from dev import open_ch, print_event   # noqa: E402

CHUNK = 1000            # DATA 최대 1024 - offset 4 (DEV_INFO max_data 로 정한다)


class Files:
  def __init__(self, args):
    self.ch, self.port = open_ch(args, on_event=print_event if getattr(args, "events", False) else None)
    info = parse_dev_info(self.ch.request(DEV_CMD_INFO)["data"])
    self.chunk = info["max_data"] - 24

  def req(self, cmd, data=b"", ok=(0,), timeout=10.0):
    p = self.ch.request(cmd, data, timeout=timeout)
    if p["err"] not in ok:
      raise RuntimeError(f"cmd 0x{cmd:04X}: {err_str(p['err'])}")
    return p

  # ── SD 파일 ──
  def ls(self, path):
    out, start = [], 0
    while True:
      d = self.req(FILE_CMD_LS, struct.pack("<H", start) + path.encode() + b"\0")["data"]
      st, cnt, more = struct.unpack("<HHB", d[:5])
      w = 5
      for _ in range(cnt):
        attr, size, fdate, ftime, nl = struct.unpack("<BIHHB", d[w:w + 10])
        out.append(dict(dir=bool(attr & 1), size=size, date=fdate, time=ftime, name=d[w + 10:w + 10 + nl].decode()))
        w += 10 + nl
      if not more:
        return out
      start = st + cnt

  def crc(self, path):
    p = self.req(FILE_CMD_CRC, path.encode() + b"\0", ok=(0, 0x0061))
    if p["err"]:
      return None
    return struct.unpack("<II", p["data"][:8])

  def put(self, data, path):
    crc = zlib.crc32(data) & 0xFFFFFFFF
    t0  = time.time()
    self.req(FILE_CMD_PUT_BEGIN, struct.pack("<II", len(data), crc) + path.encode() + b"\0")
    for off in range(0, len(data), self.chunk):
      self.req(FILE_CMD_PUT_DATA, struct.pack("<I", off) + data[off:off + self.chunk])
    r = self.req(FILE_CMD_PUT_END, timeout=30)["data"]
    size, dcrc, ms = struct.unpack("<III", r[:12])
    return time.time() - t0, ms

  def get(self, path):
    size, crc = struct.unpack("<II", self.req(FILE_CMD_GET_BEGIN, path.encode() + b"\0", timeout=30)["data"][:8])
    buf = b""
    while len(buf) < size:
      buf += self.req(FILE_CMD_GET_DATA, struct.pack("<IH", len(buf), self.chunk))["data"]
    if zlib.crc32(buf) & 0xFFFFFFFF != crc:
      raise RuntimeError("GET crc 가 다르다")
    return buf

  # ── 게임 ──
  def games(self):
    out, start, gen0 = [], 0, None
    while True:
      d = self.req(FILE_CMD_GAME_LIST, struct.pack("<H", start), timeout=10)["data"]
      gen, total, st, cnt = struct.unpack("<IHHH", d[:10])
      if gen0 is not None and gen != gen0:           # 쪽 사이에 목록이 바뀌었다 — 처음부터
        out, start, gen0 = [], 0, None
        continue
      gen0, w = gen, 10
      for _ in range(cnt):
        where, flags, size, ssize = struct.unpack("<BBII", d[w:w + 10])
        w += 10
        s = []
        for _k in range(4):
          n = d[w]
          s.append(d[w + 1:w + 1 + n].decode("utf-8", "replace"))
          w += 1 + n
        out.append(dict(where="SD" if where == 1 else "builtin", save=bool(flags & 1), running=bool(flags & 2),
                        size=size, save_size=ssize, id=s[0], title=s[1], version=s[2], dir=s[3]))
      start = st + cnt
      if start >= total or cnt == 0:
        return out

  def save_get(self, gid):
    buf, total = b"", None
    while total is None or len(buf) < total:
      p = self.req(FILE_CMD_SAVE_GET, struct.pack("<I", len(buf)) + gid.encode() + b"\0", ok=(0, 0x0061))
      if p["err"]:
        return None
      total = struct.unpack("<I", p["data"][:4])[0]
      buf  += p["data"][4:]
    return buf

  def save_put(self, gid, data):
    idb  = gid.encode()
    step = self.chunk - len(idb)
    off  = 0
    while True:
      self.req(FILE_CMD_SAVE_PUT, struct.pack("<IIB", len(data), off, len(idb)) + idb + data[off:off + step])
      off += step
      if off >= len(data):
        return


def install_list(src):
  files = []
  for root, dirs, names in os.walk(src):
    dirs[:] = sorted(d for d in dirs if not d.startswith("."))
    for n in sorted(names):
      if n.startswith(".") or n.lower().endswith(".md") or n == "save.m42":
        continue
      full = os.path.join(root, n)
      files.append((full, os.path.relpath(full, src).replace(os.sep, "/")))
  files.sort(key=lambda f: f[1] == "cart.json")       # cart.json 이 맨 끝 — 다 받은 뒤에 게임으로 보인다
  return files


def main():
  ap = argparse.ArgumentParser(description="MONO42 파일 · 게임 · 저장 (61)")
  ap.add_argument("--port")
  ap.add_argument("--events", action="store_true", help="EVENT 도 찍는다")
  sub = ap.add_subparsers(dest="what", required=True)
  s = sub.add_parser("ls");        s.add_argument("path", nargs="?", default="/games")
  s = sub.add_parser("put");       s.add_argument("local"); s.add_argument("path")
  s = sub.add_parser("install");   s.add_argument("folder"); s.add_argument("name", nargs="?")
  s = sub.add_parser("get");       s.add_argument("path"); s.add_argument("local", nargs="?")
  s = sub.add_parser("rm");        s.add_argument("-r", action="store_true"); s.add_argument("path")
  s = sub.add_parser("mkdir");     s.add_argument("path")
  sub.add_parser("games")
  s = sub.add_parser("game-rm");   s.add_argument("--keep-save", action="store_true"); s.add_argument("id")
  sub.add_parser("scan")
  s = sub.add_parser("save-get");  s.add_argument("id"); s.add_argument("local", nargs="?")
  s = sub.add_parser("save-put");  s.add_argument("id"); s.add_argument("local")
  s = sub.add_parser("save-del");  s.add_argument("id")
  sub.add_parser("time")
  sub.add_parser("abort-test")
  a = ap.parse_args()
  f = Files(a)

  try:
    if a.what == "ls":
      for e in f.ls(a.path):
        print(f"{'<dir>' if e['dir'] else e['size']:>9}  {e['name']}{'/' if e['dir'] else ''}")

    elif a.what == "put":
      data = open(a.local, "rb").read()
      sec, ms = f.put(data, a.path)
      print(f"put {a.path} {len(data)} B, {sec:.2f} s ({len(data) / 1024 / sec:.0f} KB/s), save {ms} ms on board")

    elif a.what == "install":
      name  = a.name or os.path.basename(os.path.normpath(a.folder))
      files = install_list(a.folder)
      t0, sent, same = time.time(), 0, 0
      for full, rel in files:
        data = open(full, "rb").read()
        path = f"/games/{name}/{rel}"
        c    = f.crc(path)
        if c == (len(data), zlib.crc32(data) & 0xFFFFFFFF):
          same += 1
          continue
        sec, _ = f.put(data, path)
        sent  += len(data)
        print(f"  {rel:<32} {len(data):>8} B  {sec:.2f} s")
      dt = time.time() - t0
      print(f"install /games/{name}: {len(files)} files, {len(files) - same} sent ({sent} B), {same} same, {dt:.1f} s")

    elif a.what == "get":
      data = f.get(a.path)
      if a.local:
        open(a.local, "wb").write(data)
      print(f"get {a.path} {len(data)} B" + ("" if a.local else f"\n{data[:400]!r}"))

    elif a.what == "rm":
      f.req(FILE_CMD_RM, bytes([1 if a.r else 0]) + a.path.encode() + b"\0", timeout=60)
      print(f"rm {a.path} OK")

    elif a.what == "mkdir":
      f.req(FILE_CMD_MKDIR, a.path.encode() + b"\0")
      print(f"mkdir {a.path} OK")

    elif a.what == "games":
      t0 = time.time()
      gs = f.games()
      for g in gs:
        save = f"save {g['save_size']} B" if g["save"] else "-"
        print(f"{g['where']:<8} {g['id']:<14} {g['version']:<8} {g['size'] // 1024:>5} KB  {save:<14} "
              f"{'RUN ' if g['running'] else ''}{g['title']}  {('/games/' + g['dir']) if g['dir'] else ''}")
      print(f"{len(gs)} games, {(time.time() - t0) * 1000:.0f} ms")

    elif a.what == "game-rm":
      f.req(FILE_CMD_GAME_RM, bytes([1 if a.keep_save else 0]) + a.id.encode() + b"\0", timeout=60)
      print(f"game-rm {a.id} OK")

    elif a.what == "scan":
      f.req(FILE_CMD_GAME_SCAN)
      print("scan requested")

    elif a.what == "save-get":
      data = f.save_get(a.id)
      if data is None:
        print(f"{a.id}: no save")
      elif a.local:
        open(a.local, "wb").write(data)
        print(f"save {a.id} {len(data)} B -> {a.local}")
      else:
        print(f"save {a.id} {len(data)} B\n{data.decode('utf-8', 'replace')}")

    elif a.what == "save-put":
      data = open(a.local, "rb").read()
      f.save_put(a.id, data)
      print(f"save-put {a.id} {len(data)} B OK")

    elif a.what == "save-del":
      f.req(FILE_CMD_SAVE_DEL, a.id.encode() + b"\0")
      print(f"save-del {a.id} OK")

    elif a.what == "time":
      tz = -time.altzone // 60 if time.localtime().tm_isdst > 0 else -time.timezone // 60
      f.req(DEV_CMD_TIME_SET, struct.pack("<Ih", int(time.time()), tz))
      print(f"time set {time.strftime('%Y-%m-%d %H:%M:%S')} tz {tz:+d} min")

    elif a.what == "abort-test":
      data = os.urandom(5000)
      crc  = zlib.crc32(data) & 0xFFFFFFFF
      f.req(FILE_CMD_PUT_BEGIN, struct.pack("<II", len(data), crc) + b"/m42test/abort.bin\0")
      f.req(FILE_CMD_PUT_DATA, struct.pack("<I", 0) + data[:1000])
      f.req(FILE_CMD_PUT_ABORT)
      p = f.ch.request(FILE_CMD_PUT_DATA, struct.pack("<I", 1000) + data[1000:2000])
      print(f"after ABORT, PUT_DATA -> {err_str(p['err'])}")
      p = f.ch.request(FILE_CMD_CRC, b"/m42test/abort.bin\0")
      print(f"file after ABORT -> {err_str(p['err'])}")
      f.req(FILE_CMD_PUT_BEGIN, struct.pack("<II", len(data), crc ^ 1) + b"/m42test/abort.bin\0")
      f.req(FILE_CMD_PUT_DATA, struct.pack("<I", 0) + data[:1000])
      p = f.ch.request(FILE_CMD_PUT_DATA, struct.pack("<I", 3000) + data[3000:4000])
      print(f"PUT_DATA out of order -> {err_str(p['err'])}, got {struct.unpack('<I', p['data'][:4])[0]}")
      for off in range(1000, len(data), 1000):
        f.req(FILE_CMD_PUT_DATA, struct.pack("<I", off) + data[off:off + 1000])
      p = f.ch.request(FILE_CMD_PUT_END)
      print(f"PUT_END with wrong crc -> {err_str(p['err'])}")
      print("leave a PUT open and wait 11 s (board drops it after 10 s idle)...")
      f.req(FILE_CMD_PUT_BEGIN, struct.pack("<II", len(data), crc) + b"/m42test/abort.bin\0")
      f.req(FILE_CMD_PUT_DATA, struct.pack("<I", 0) + data[:1000])
      time.sleep(11)
      p = f.ch.request(FILE_CMD_PUT_DATA, struct.pack("<I", 1000) + data[1000:2000])
      print(f"after 11 s idle, PUT_DATA -> {err_str(p['err'])}")

  except RuntimeError as e:
    sys.exit(f"오류: {e}")


if __name__ == "__main__":
  main()
