#!/usr/bin/env python3
"""기기의 플래시 자산 crc 를 보고 다를 때만 asset.uf2 를 굽는다 (40).

  python3 tools/asset_sync.py [build/asset] [--force]

기기 crc 는 CLI `asset info` 로 읽는다: baram-term 이 포트를 쥐고 있으면 baram-ctl 로, 아니면 CDC 0 을 직접 연다.
굽기는 firm-sdk/tools/flash.py (1200 bps 터치 → BOOTSEL → UF2 복사). baram-term 이 있으면 release · resume 한다.
"""
import os
import re
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
FLASH = os.path.normpath(os.path.join(HERE, '../../firm-sdk/tools/flash.py'))
BARAM_CTL = shutil.which('baram-ctl') or os.path.expanduser(
    '~/.claude/plugins/cache/baram/baram-term/0.1.0/bin/baram-ctl')


def baram(*args, timeout=10):
    if not os.path.exists(BARAM_CTL):
        return None
    try:
        r = subprocess.run([BARAM_CTL, *args], capture_output=True, text=True, timeout=timeout)
    except Exception:
        return None
    return r.stdout if r.returncode == 0 else None


def device_info():
    out = baram('send', 'asset info', '--until', r'cli# $', '--timeout', '5')
    if out is not None:
        return out, True
    try:
        import serial
        from serial.tools import list_ports
    except ImportError:
        return None, False
    # CDC 0 (CLI) = 같은 기기의 두 포트 중 이름이 앞선 것 (macOS …01 · …03). 재부팅 직후면 생길 때까지 기다린다
    end = time.time() + 10
    port = None
    while time.time() < end and port is None:
        ports = sorted(p.device for p in list_ports.comports() if p.vid == 0xCAFE and p.pid == 0x4D42)
        port = ports[0] if ports else None
        if port is None:
            time.sleep(0.5)
    if port is None:
        return None, False
    time.sleep(1)
    with serial.Serial(port, 115200, timeout=0.3) as s:
        s.reset_input_buffer()
        s.write(b'\r\nasset info\r\n')
        end = time.time() + 3
        buf = b''
        while time.time() < end and b'(of' not in buf and not re.search(rb'crc\s*:.*ms\)', buf):
            buf += s.read(512)
        buf += s.read(2048)
        return buf.decode(errors='replace'), False
    return None, False


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    force = '--force' in sys.argv
    out_dir = args[0] if args else os.path.join(HERE, '../build/asset')
    txt = open(os.path.join(out_dir, 'asset.txt')).read()
    want = re.search(r'crc ([0-9A-F]{8})', txt).group(1)

    info, via_baram = device_info()
    have = None
    if info:
        m = re.search(r'crc\s*:\s*([0-9A-F]{8}) OK', info)
        have = m.group(1) if m else None
    print(f'asset: build {want}, device {have or "none / unknown"}')
    if have == want and not force:
        print('asset: same, skip')
        return 0

    if via_baram:
        baram('release')
    r = subprocess.run([sys.executable, FLASH, os.path.join(out_dir, 'asset.uf2')])
    if via_baram:
        time.sleep(6)
        baram('resume')
    return r.returncode


if __name__ == '__main__':
    sys.exit(main())
