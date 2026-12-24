#!/usr/bin/env python3
"""BLE 속도 재기 (docs/35-ble.md 13절) — 보드의 `rf link` 시험 모드를 CLI 로 바꿔 가며 PC 와 잰다.

  uv run --python 3.12 --with bleak --with pyserial python tools/rf_link.py [CLI 포트] [--sec 5] [--only 이름,이름]

  m-down  모듈 → PC   (무선만)        down  앱 → 모듈 → PC
  m-up    PC → 모듈   (무선만)        up    PC → 모듈 → 앱
  m-echo  모듈까지 왕복               echo  앱까지 왕복
받은 자료는 모두 내용을 본다 (o 번째 바이트 = (o ^ o >> 8) & 0xFF).
"""
import argparse, asyncio, glob, re, struct, sys, time
import serial
from bleak import BleakClient, BleakScanner

SVC = "6d6f6e6f-3432-4c4b-8000-35a7c10e0001"
RX  = "6d6f6e6f-3432-4c4b-8000-35a7c10e0002"
TX  = "6d6f6e6f-3432-4c4b-8000-35a7c10e0003"
WINDOW = 12288
PAT = bytes((o ^ (o >> 8)) & 0xFF for o in range(65536))


class Cli:
    def __init__(self, port):
        self.s = serial.Serial(port, 115200, timeout=0.02)

    def cmd(self, c, sec=2.0):
        self.s.reset_input_buffer()
        self.s.write((c + "\r").encode())
        b, t = b"", time.time()
        while time.time() - t < sec and not b.rstrip().endswith(b"cli#"):
            b += self.s.read(4096)
        return b.decode(errors="replace").replace("cli# ", "").strip().split("\n", 1)[-1].strip()

    async def acmd(self, c, sec=2.0):
        return await asyncio.to_thread(self.cmd, c, sec)


class Bench:
    def __init__(self, cli, cl):
        self.cli, self.cl = cli, cl
        self.on_data = lambda d: None

    def notify(self, _, d):
        self.on_data(bytes(d))

    async def mode(self, m):
        self.on_data = lambda d: None
        r = await self.cli.acmd("rf link mode none")
        await asyncio.sleep(0.4)                       # 오는 중이던 것을 흘려보낸다
        return r

    async def down(self, sec, by_app):
        await self.mode("none")
        st = dict(n=0, bad=0, t0=None, t1=None, gap=0.0)

        def got(d):
            now = time.perf_counter()
            if st["t0"] is None:
                st["t0"], st["first"] = now, len(d)
            else:
                st["gap"] = max(st["gap"], now - st["t1"])
            st["t1"] = now
            o = st["n"] & 0xFFFF
            exp = (PAT + PAT)[o:o + len(d)]
            if d != exp:
                st["bad"] += 1
            st["n"] += len(d)
        self.on_data = got
        if by_app:
            kb = int(sec * 60)
            out = await self.cli.acmd(f"rf link src {kb}", sec * 6 + 5)
            await asyncio.sleep(1.0)
            ok = st["n"] == kb * 1024
        else:
            await self.cli.acmd("rf link mode msrc")
            await asyncio.sleep(sec)
            out, ok = "", True
        n, dt = st["n"], (st["t1"] or 0) - (st["t0"] or 0)
        await self.mode("none")
        print(f"  {(n - st.get('first', 0)) / dt / 1000 if dt else 0:6.1f} KB/s  {n} B, bad {st['bad']}, "
              f"max gap {st['gap'] * 1000:.0f} ms{'' if ok else ', LOST BYTES'}  {out}")

    async def up(self, sec, by_app, chunk):
        await self.mode("none")
        ev, st = asyncio.Event(), dict(ack=0, bad=0)

        def got(d):
            if len(d) >= 8:
                st["ack"], st["bad"] = struct.unpack("<II", d[:8])
                ev.set()
        self.on_data = got
        await self.cli.acmd("rf link mode " + ("sink" if by_app else "msink"))
        sent, t0, stuck = 0, time.perf_counter(), False
        while time.perf_counter() - t0 < sec and not stuck:
            while sent + chunk - st["ack"] > WINDOW:
                ev.clear()
                try:
                    await asyncio.wait_for(ev.wait(), 3)
                except asyncio.TimeoutError:
                    stuck = True
                    break
            o = sent & 0xFFFF
            await self.cl.write_gatt_char(RX, (PAT + PAT)[o:o + chunk], response=False)
            sent += chunk
        dt = time.perf_counter() - t0
        await asyncio.sleep(0.5)
        info = await self.cli.acmd("rf link info")
        lost = re.search(r"lost (\d+)", info)
        print(f"  {st['ack'] / dt / 1000:6.1f} KB/s  sent {sent}, acked {st['ack']}, bad {st['bad']}, "
              f"module lost total {lost.group(1) if lost else '?'}{', STUCK' if stuck else ''}")
        await self.mode("none")

    async def echo(self, by_app, size, count=100):
        await self.mode("none")
        ev, buf = asyncio.Event(), bytearray()

        def got(d):
            buf.extend(d)
            if len(buf) >= size:
                ev.set()
        self.on_data = got
        await self.cli.acmd("rf link mode " + ("echo" if by_app else "mecho"))
        ts, bad = [], 0
        for i in range(count):
            msg = bytes((i + k) & 0xFF for k in range(size))
            buf.clear(); ev.clear()
            t = time.perf_counter()
            await self.cl.write_gatt_char(RX, msg, response=False)
            try:
                await asyncio.wait_for(ev.wait(), 2)
            except asyncio.TimeoutError:
                bad += 1
                continue
            ts.append((time.perf_counter() - t) * 1000)
            bad += bytes(buf) != msg
        ts.sort()
        if ts:
            print(f"  {size:3d} B : median {ts[len(ts) // 2]:.1f} ms, 95% {ts[int(len(ts) * .95)]:.1f}, max {ts[-1]:.1f}, bad {bad}")
        else:
            print(f"  {size:3d} B : no reply")
        await self.mode("none")


async def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("port", nargs="?")
    ap.add_argument("--sec", type=float, default=5)
    ap.add_argument("--only", default="m-down,down,m-up,up,m-echo,echo")
    a = ap.parse_args()
    port = a.port or (sorted(glob.glob("/dev/cu.usbmodem*")) + [None])[0]
    if port is None:
        sys.exit("no board")
    cli = Cli(port)
    print(cli.cmd("rf link on"))
    try:
        t = time.time()
        found = await BleakScanner.find_device_by_filter(lambda d, ad: SVC in ad.service_uuids, timeout=10)
        if found is None:
            sys.exit("not found (rf link info)")
        async with BleakClient(found) as cl:
            b = Bench(cli, cl)
            await cl.start_notify(TX, b.notify)
            print(f"connected in {time.time() - t:.1f} s, mtu {cl.mtu_size}")
            chunk = min(244, cl.mtu_size - 3)
            await asyncio.sleep(1)
            print(await cli.acmd("rf link info"))
            for name in a.only.split(","):
                print(name)
                if name.endswith("down"):
                    await b.down(a.sec, name == "down")
                elif name.endswith("up"):
                    await b.up(a.sec, name == "up", chunk)
                else:
                    for size in (16, 244):
                        await b.echo(name == "echo", size)
            print(await cli.acmd("rf link info"))
    finally:
        print(cli.cmd("rf link off"))


asyncio.run(main())
