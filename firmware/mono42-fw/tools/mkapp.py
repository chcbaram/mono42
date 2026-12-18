#!/usr/bin/env python3
"""
mkapp.py — 앱 이미지에 부트로더가 보는 TAG 를 붙여 UF2 를 만든다 (42)

  mkapp.py <mono42-fw.bin> <hw_def.h> <out.uf2>     (out.bin 도 만든다 — download.py 용)

플래시 0x040000 (4 KB) 에 TAG, 0x041000 부터 이미지. TAG 는 부트로더 boot.h 의 app_tag_t 와 같다:

  magic  "M42P" · fmt 1 · addr (이미지 XIP 주소) · size · crc (이미지 CRC32 = zlib) · ver[32] · tag_crc (앞 52 B 의 CRC32)

UF2 는 RP2350 absolute 가족 — 파티션과 상관없이 그 주소에 쓴다 (mkasset.py 와 같다).
TAG 섹터의 나머지는 0xFF (지운 상태) 로 채운다.
"""
import os
import re
import struct
import sys
import zlib

APP_OFS    = 0x040000                       # bsp/board/mono42.h MONO42_FLASH_APP_OFS
IMG_OFS    = APP_OFS + 0x1000
SLOT_OFS   = 0x320000
XIP_BASE   = 0x10000000
TAG_SECTOR = 0x1000
UF2_FAMILY_ABSOLUTE = 0xE48BFF57


def to_uf2(blob, addr):
    blocks = [blob[i:i + 256] for i in range(0, len(blob), 256)]
    out = b''
    for n, b in enumerate(blocks):
        b = b.ljust(256, b'\xff')
        hdr = struct.pack('<IIIIIIII', 0x0A324655, 0x9E5D5157, 0x00002000, addr + n * 256, 256, n, len(blocks),
                          UF2_FAMILY_ABSOLUTE)
        out += hdr + b + b'\0' * (476 - 256) + struct.pack('<I', 0x0AB16F30)
    return out


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    img = open(sys.argv[1], 'rb').read()
    m = re.search(r'_DEF_FIRMWATRE_VERSION\s+"([^"]+)"', open(sys.argv[2]).read())
    ver = m.group(1) if m else 'unknown'

    if len(img) > SLOT_OFS - IMG_OFS:
        sys.exit('mkapp: image too big (%d B)' % len(img))
    img = img + b'\xff' * ((-len(img)) % 4)   # 4 B 단위 (부트로더 CRC 는 바이트 단위라 상관없지만 쓰기 단위에 맞춘다)

    head = struct.pack('<4sIIII32s', b'M42P', 1, XIP_BASE + IMG_OFS, len(img), zlib.crc32(img) & 0xFFFFFFFF,
                       ver.encode()[:31])
    tag = head + struct.pack('<I', zlib.crc32(head) & 0xFFFFFFFF)
    blob = tag.ljust(TAG_SECTOR, b'\xff') + img

    open(sys.argv[3], 'wb').write(to_uf2(blob, XIP_BASE + APP_OFS))
    # 같은 묶음 (TAG 섹터 + 이미지) 을 .bin 으로도 — download.py 가 부트로더로 보낸다 (43)
    open(os.path.splitext(sys.argv[3])[0] + '.bin', 'wb').write(blob)
    print('mkapp: %s, %d B, crc %08X -> %s' % (ver, len(img), zlib.crc32(img) & 0xFFFFFFFF, sys.argv[3]))


if __name__ == '__main__':
    main()
