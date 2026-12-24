#!/usr/bin/env python3
"""GitHub 릴리스 묶음 만들기 (docs/47-release.md). studio 가 받아 굽는다.

  python3 tools/mkrelease.py                 빌드 + 묶음 → build/release/<앱 판>/
  python3 tools/mkrelease.py --no-build      있는 빌드 결과로
  python3 tools/mkrelease.py --publish       묶음을 만든 뒤 GitHub 에 릴리스로 올린다 (공개!)

묶음: 앱 · 글꼴 · 무선 모듈 · 부트로더 + manifest.json (판 · 크기 · sha256) + LICENSES.txt
"""
import argparse
import datetime
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys

FW   = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(FW)                                   # firmware/
SDK  = os.path.join(ROOT, "firm-sdk")
RT   = os.path.join(SDK, "upstream/mono42-studio/runtime")
LIB  = os.path.join(FW, "src/lib")
GB   = os.path.join(FW, "src/ap/modules/ui/app/game/gb")
NCS  = os.environ.get("NCS_ROOT", "/opt/nordic/ncs/v3.1.0")
REPO = "chcbaram/mono42"

# kind 는 studio 가 어디에 쓸지 고르는 열쇠. 모르는 kind 는 studio 가 건너뛴다
FILES = [
  ("firmware", "mono42-fw/build/src/mono42-fw-app.bin",                            "mono42-fw-app.bin",  "mono42-fw/src/hw/hw_def.h"),
  ("fonts",    "mono42-fw/build/asset/asset.bin",                                  "mono42-fonts.bin",   None),
  ("module",   "mono42-rf-nrf52/build/mono42-rf-nrf52/zephyr/zephyr.bin",          "mono42-rf-nrf52.bin", "mono42-rf-nrf52/src/hw/hw_def.h"),
  ("boot",     "mono42-boot/build/src/mono42-boot.uf2",                            "mono42-boot.uf2",    "mono42-boot/src/hw/hw_def.h"),
]

# (이름, 파일, "file" 통째 | "head" 첫 주석 | "tail" 마지막 주석)
NOTICES = [
  ("pico-sdk",                        f"{SDK}/pico-sdk/LICENSE.TXT", "file"),
  ("TinyUSB",                         f"{SDK}/pico-sdk/lib/tinyusb/LICENSE", "file"),
  ("FreeRTOS Kernel",                 f"{SDK}/FreeRTOS-Kernel/LICENSE.md", "file"),
  ("FreeRTOS RP2350 port",            f"{SDK}/FreeRTOS-Kernel/portable/ThirdParty/Community-Supported-Ports/GCC/RP2350_ARM_NTZ/LICENSE.md", "file"),
  ("CMSIS-FreeRTOS",                  f"{LIB}/cmsis_rtos2/LICENSE.CMSIS-FreeRTOS", "file"),
  ("CMSIS 6",                         f"{LIB}/cmsis_rtos2/LICENSE.CMSIS_6", "file"),
  ("Lua",                             f"{ROOT}/firm-sdk/upstream/mono42-studio/runtime/lua/src/lua.h", "tail"),
  ("FatFs",                           f"{LIB}/fatfs/ff.c", "head"),
  ("littlefs",                        f"{LIB}/littlefs/LICENSE.md", "file"),
  ("TLSF",                            f"{LIB}/tlsf/tlsf.h", "head"),
  ("SDIO_RP2350",                     f"{LIB}/sdio_rp2350/LICENSE.md", "file"),
  ("Walnut-CGB",                      f"{GB}/core/walnut/LICENSE", "file"),
  ("minigb_apu (MIT)",                f"{GB}/apu/minigb_apu/minigb_apu.c", "head"),
  ("Galmuri fonts",                   f"{RT}/fonts/OFL-Galmuri.txt", "file"),
  ("NeoDunggeunmo font",              f"{RT}/fonts/OFL-neodgm.txt", "file"),
  ("Zephyr (wireless module)",        f"{NCS}/zephyr/LICENSE", "file"),
  ("nRF Connect SDK / nrfxlib (wireless module)", f"{NCS}/nrfxlib/LICENSE", "file"),
  ("MPSL attributions (wireless module)",         f"{NCS}/nrfxlib/mpsl/LICENSE-ATTRIBUTION.txt", "file"),
  ("nrfx (wireless module)",          f"{NCS}/modules/hal/nordic/zephyr/LICENSE.txt", "file"),
  ("nrf_oberon (wireless module)",    f"{NCS}/nrfxlib/crypto/nrf_oberon/license.txt", "file"),
  ("nrf_cc310_platform (wireless module)", f"{NCS}/nrfxlib/crypto/nrf_cc310_platform/license.txt", "file"),
  ("SoftDevice Controller (wireless module)", f"{NCS}/nrfxlib/softdevice_controller/license.txt", "file"),
  ("newlib",                          f"{NCS}/modules/lib/picolibc/COPYING.NEWLIB", "file"),
  ("picolibc (wireless module)",      f"{NCS}/modules/lib/picolibc/COPYING.picolibc", "file"),
  ("Mbed TLS (wireless module)",      f"{NCS}/modules/crypto/mbedtls/LICENSE", "file"),
]


def run(*cmd, cwd=ROOT):
  r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
  if r.returncode:
    sys.exit(f"실패: {' '.join(cmd)}\n{r.stdout[-1500:]}{r.stderr[-1500:]}")
  return r.stdout.strip()


def build():
  for p in ("mono42-fw", "mono42-boot"):
    d = os.path.join(ROOT, p)
    run("cmake", "-S", ".", "-B", "build", "-G", "Ninja", cwd=d)
    run("cmake", "--build", "build", cwd=d)
    print(f"build     : {p}")
  run("./build.sh", cwd=os.path.join(ROOT, "mono42-rf-nrf52"))
  print("build     : mono42-rf-nrf52")


def version_of(path):
  m = re.search(r'#define\s+_DEF_FIRMWATRE_VERSION\s+"([VBN]\d{6}R\d+)"', open(os.path.join(ROOT, path), encoding="utf-8").read())
  return m.group(1) if m else sys.exit(f"판을 찾지 못했다: {path}")


def notice(path, how):
  t = open(path, encoding="utf-8", errors="replace").read()
  if how == "file":
    return t.strip()
  c = re.findall(r"/\*.*?\*/", t, re.S)
  pick = c[0] if how == "head" else c[-1]
  return "\n".join(l.rstrip() for l in pick.splitlines()).strip()


def licenses():
  out = ["MONO42 firmware is released under the MIT License.", "It contains the third-party software below.", ""]
  out += [open(os.path.join(ROOT, "../LICENSE"), encoding="utf-8").read().strip(), ""]
  for name, path, how in NOTICES:
    if not os.path.exists(path):
      sys.exit(f"라이선스 파일이 없다: {name} — {path}")
    out += ["", "=" * 78, name, "=" * 78, "", notice(path, how), ""]
  return "\n".join(out)


def changes(ver):
  """docs/changelog.md 에서 이 판의 절 (없으면 빈 글)."""
  t = open(os.path.join(ROOT, "docs/changelog.md"), encoding="utf-8").read()
  m = re.search(rf"^## {ver}\n(.*?)(?=^## |\Z)", t, re.S | re.M)
  return m.group(1).strip() if m else ""


def main():
  ap = argparse.ArgumentParser(description="GitHub 릴리스 묶음 만들기")
  ap.add_argument("--no-build", action="store_true")
  ap.add_argument("--publish",  action="store_true", help="GitHub 에 올린다 (공개)")
  a = ap.parse_args()

  # 고친 채로 낸 판은 나중에 무엇이었는지 알 수 없다
  dirty = run("git", "status", "--porcelain", "--", ".")
  if dirty and a.publish:
    sys.exit(f"커밋하지 않은 것이 있다:\n{dirty}")
  if not a.no_build:
    build()

  lic = licenses()
  ver = version_of(FILES[0][3])
  notes = changes(ver)
  if not notes and a.publish:
    sys.exit(f"docs/changelog.md 에 {ver} 의 변경사항이 없다 — 적고 커밋한 뒤 올린다")
  out = os.path.join(FW, "build/release", ver)
  shutil.rmtree(out, ignore_errors=True)
  os.makedirs(out)
  files = []
  for kind, src, name, hdr in FILES:
    data = open(os.path.join(ROOT, src), "rb").read()
    v    = version_of(hdr) if hdr else ""
    flat = b"".join(data[i + 32:i + 32 + 256] for i in range(0, len(data), 512)) if name.endswith(".uf2") else data
    if v and v.encode() not in flat:
      sys.exit(f"{src}: 소스의 판 {v} 이 이미지에 없다 — 다시 빌드한다")
    if re.search(rb"/Users/|/home/", flat):
      sys.exit(f"{src}: 이미지에 개인 경로가 들어 있다")
    open(os.path.join(out, name), "wb").write(data)
    files.append(dict(kind=kind, name=name, version=v, size=len(data), sha256=hashlib.sha256(data).hexdigest()))
    print(f"{kind:10}: {name:22} {v:11} {len(data):8} B")
  man = dict(format=1, version=ver, date=datetime.date.today().isoformat(), commit=run("git", "rev-parse", "HEAD"), files=files)
  open(os.path.join(out, "manifest.json"), "w").write(json.dumps(man, indent=2) + "\n")
  open(os.path.join(out, "LICENSES.txt"), "w", encoding="utf-8").write(lic)
  print(f"notes     :\n{notes or '(docs/changelog.md 에 없다)'}")
  print(f"release   : {os.path.relpath(out)}{'  (커밋하지 않은 것이 있다 — 시험용)' if dirty else ''}")

  if a.publish:
    run("git", "fetch", "-q", "origin")
    if man["commit"] != run("git", "rev-parse", "origin/main"):
      sys.exit("이 커밋이 origin/main 이 아니다 — 먼저 푸시한다")
    print(run("gh", "release", "create", ver, "-R", REPO, "--target", man["commit"], "--title", ver, "--notes", notes,
              *[os.path.join(out, n) for n in sorted(os.listdir(out))]))


if __name__ == "__main__":
  main()
