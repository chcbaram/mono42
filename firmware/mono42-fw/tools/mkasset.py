#!/usr/bin/env python3
"""플래시 자산 영역 묶음 "M42A" 를 만든다 (40). 같은 입력이면 늘 같은 바이트 (studio 도 같은 형식을 만든다).

  python3 tools/mkasset.py <out_dir> <file> [<file> ...] [--ver N] [--tag TEXT]

  항목 이름 = 파일 이름에서 확장자를 뺀 것 ("galmuri11.m42f" → "galmuri11"), 이름순.
  out_dir 에 asset.bin · asset.uf2 (BOOTSEL 로 굽는 것, 절대 주소) · asset.txt (crc 등) 를 쓴다.

형식 (service/asset/asset.h 와 같다, 모두 little endian):
  머리 48 B : magic "M42A" · fmt 1 · count · size (머리 포함 전체) · crc · ver · tag[24]
             crc = 머리 뒤 (표 + 데이터) 전부의 CRC32 (zlib.crc32 와 같음)
  표 count × 32 B : name[24] (NUL 끝, 0 채움) · ofs (영역 처음부터) · len
  데이터 : 항목마다 4 B 정렬, 빈 곳은 0
"""
import argparse
import os
import struct
import sys
import zlib

ASSET_ADDR = 0x10000000 + 0x620000         # MONO42_FLASH_ASSET_OFS (bsp/board/mono42.h)
ASSET_SIZE = 0x200000
FMT = 1
UF2_FAMILY_ABSOLUTE = 0xE48BFF57           # RP2350 "absolute" — 파티션과 상관없이 주소 그대로


def build(files, ver, tag):
    items = sorted(((os.path.splitext(os.path.basename(f))[0], open(f, 'rb').read()) for f in files))
    for name, _ in items:
        if len(name.encode()) >= 24:
            sys.exit(f'name too long: {name}')
    count = len(items)
    ofs = 48 + 32 * count
    table = b''
    data = b''
    for name, blob in items:
        pad = (-ofs) % 4
        data += b'\0' * pad
        ofs += pad
        table += struct.pack('<24sII', name.encode(), ofs, len(blob))
        data += blob
        ofs += len(blob)
    data += b'\0' * ((-ofs) % 4)
    body = table + data
    size = 48 + len(body)
    if size > ASSET_SIZE:
        sys.exit(f'asset {size} B > area {ASSET_SIZE} B')
    crc = zlib.crc32(body) & 0xFFFFFFFF
    head = struct.pack('<4sIIIII24s', b'M42A', FMT, count, size, crc, ver, tag.encode()[:23])
    return head + body, crc, items


def to_uf2(blob, addr):
    blocks = [blob[i:i + 256] for i in range(0, len(blob), 256)]
    out = b''
    for n, b in enumerate(blocks):
        b = b.ljust(256, b'\0')
        hdr = struct.pack('<IIIIIIII', 0x0A324655, 0x9E5D5157, 0x00002000, addr + n * 256, 256, n, len(blocks),
                          UF2_FAMILY_ABSOLUTE)
        out += hdr + b + b'\0' * (476 - 256) + struct.pack('<I', 0x0AB16F30)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out_dir')
    ap.add_argument('files', nargs='+')
    ap.add_argument('--ver', type=int, default=1)
    ap.add_argument('--tag', default='fonts')
    a = ap.parse_args()

    blob, crc, items = build(a.files, a.ver, a.tag)
    os.makedirs(a.out_dir, exist_ok=True)
    open(os.path.join(a.out_dir, 'asset.bin'), 'wb').write(blob)
    open(os.path.join(a.out_dir, 'asset.uf2'), 'wb').write(to_uf2(blob, ASSET_ADDR))
    with open(os.path.join(a.out_dir, 'asset.txt'), 'w') as f:
        f.write(f'crc {crc:08X}\nsize {len(blob)}\nver {a.ver}\ntag {a.tag}\n')
        for name, b in items:
            f.write(f'item {name} {len(b)}\n')
    print(f'asset: {len(items)} items, {len(blob)} B, crc {crc:08X} -> {a.out_dir}/asset.uf2')


if __name__ == '__main__':
    main()
