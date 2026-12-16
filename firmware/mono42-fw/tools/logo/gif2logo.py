#!/usr/bin/env python3
"""
gif2logo.py — 부팅 로고 GIF 를 1비트 프레임 C 배열로 (31)

  python3 gif2logo.py [--scale 0.5] [--black-bg] [--preview out.png] [boot_logo.gif] [logo_img.c]

  - 크기 : --scale 배 (기본 0.5, 552x204 → 272x102). 가로는 8 의 배수로. BOX 로 줄이고 128 로 자른다.
  - --preview : 가장 많이 보이는 프레임을 400x300 화면에 놓은 그림 (흰 바탕 = 화면 밖 테두리)
  - 색   : 기본은 뒤집어 흰 바탕에 검은 그림 (GIF 는 검은 바탕에 흰 그림). --black-bg 면 GIF 그대로
  - 비트 : 1 = 검정 (런타임 m42_fb · st7305 fb 와 같다), 한 줄 = w/8 바이트, MSB 가 왼쪽
  - 압축 : 프레임마다 앞 프레임과 XOR (첫 프레임은 바탕과), 토큰으로 묶는다
             t < 0x80  : 0 바이트 t+1 개 (바뀌지 않음)
             t >= 0x80 : 뒤따르는 바이트 t-0x7F 개 (1 ~ 128) 를 XOR
  필요 : Pillow (pip install pillow)
"""
import os
import sys
from PIL import Image

import argparse

here = os.path.dirname(os.path.abspath(__file__))
ap = argparse.ArgumentParser()
ap.add_argument("--scale", type=float, default=0.5)
ap.add_argument("--preview")
ap.add_argument("--black-bg", action="store_true")
ap.add_argument("src", nargs="?", default=os.path.join(here, "boot_logo.gif"))
ap.add_argument("dst", nargs="?", default=os.path.join(here, "../../src/ap/modules/ui/logo/logo_img.c"))
args = ap.parse_args()
src, dst = args.src, args.dst

im = Image.open(src)
W = int(im.size[0] * args.scale) // 8 * 8
H = int(im.size[1] * args.scale)
STRIDE = W // 8
BG = 0xFF if args.black_bg else 0x00                 # 바탕 바이트 (1 = 검정)


def frame_bytes(i):
    im.seek(i)
    g = im.convert("L").resize((W, H), Image.BOX)
    px = g.load()
    out = bytearray(STRIDE * H)
    for y in range(H):
        for x in range(W):
            if (px[x, y] < 128) == bool(BG):         # 바탕과 같은 쪽이면 바탕 색
                out[y * STRIDE + x // 8] |= 0x80 >> (x & 7)
    return out


def encode(delta):
    out = bytearray()
    i, n = 0, len(delta)
    while i < n:
        if delta[i] == 0:
            j = i
            while j < n and delta[j] == 0 and j - i < 128:
                j += 1
            out.append(j - i - 1)
            i = j
        else:
            j = i
            # 0 이 둘 넘게 이어지기 전까지는 그대로 담는다
            while j < n and j - i < 128 and not (delta[j] == 0 and j + 1 < n and delta[j + 1] == 0):
                j += 1
            out.append(0x7F + (j - i))
            out += delta[i:j]
            i = j
    return out


frames, delays = [], []
prev = bytearray(bytes([BG]) * (STRIDE * H))
for i in range(im.n_frames):
    cur = frame_bytes(i)
    delays.append(im.info.get("duration", 30))
    frames.append(encode(bytes(a ^ b for a, b in zip(cur, prev))))
    prev = cur

data = b"".join(frames)

if args.preview:
    best = max(range(im.n_frames), key=lambda i: sum(bin(b ^ BG).count("1") for b in frame_bytes(i)))
    fb = frame_bytes(best)
    scr = Image.new("L", (400, 300), 0 if BG else 255)
    ox, oy = (400 - W) // 2 // 8 * 8, (300 - H) // 2
    for y in range(H):
        for x in range(W):
            black = fb[y * STRIDE + x // 8] & (0x80 >> (x & 7))
            scr.putpixel((ox + x, oy + y), 0 if black else 255)
    out = Image.new("L", (404, 304), 128)
    out.paste(scr, (2, 2))
    out.save(args.preview)
delay = max(set(delays), key=delays.count)

with open(dst, "w") as f:
    f.write("// gif2logo.py 가 만든 파일 — 고치지 말고 다시 만든다 (tools/logo)\n")
    f.write(f"// {os.path.basename(src)} : {im.size[0]}x{im.size[1]} → {W}x{H}, {len(frames)} 프레임, "
            f"{delay} ms, {len(data)} B (원본 {STRIDE * H * len(frames)} B)\n")
    f.write('#include "logo.h"\n\n\n')
    f.write("static const uint8_t logo_data[] =\n{\n")
    for k in range(0, len(data), 16):
        f.write("  " + ", ".join(f"0x{b:02X}" for b in data[k:k + 16]) + ",\n")
    f.write("};\n\n")
    f.write("const logo_img_t logo_img =\n{\n")
    f.write(f"  .width    = {W},\n  .height   = {H},\n  .frames   = {len(frames)},\n")
    f.write(f"  .delay_ms = {delay},\n  .bg       = 0x{BG:02X},\n  .size     = sizeof(logo_data),\n  .p_data   = logo_data,\n}};\n")

print(f"{W}x{H}, {len(frames)} frames, {delay} ms, {len(data)} bytes -> {dst}")
