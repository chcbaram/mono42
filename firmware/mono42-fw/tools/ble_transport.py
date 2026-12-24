"""CmdChannel 의 BLE 전송 층 (docs/35-ble.md 14절). 도구에 --port ble 을 주면 쓴다.

기기에서 먼저 무선을 켠다 (CLI `rf link on`). bleak 이 필요하다:
  uv run --python 3.12 --with bleak --with pyserial python tools/dev.py --port ble info
비동기 bleak 을 다른 스레드에서 돌려 SerialTransport 와 같은 read · write 로 보이게 한다.
"""
import asyncio
import queue
import sys
import threading

SVC = "6d6f6e6f-3432-4c4b-8000-35a7c10e0001"
RX  = "6d6f6e6f-3432-4c4b-8000-35a7c10e0002"
TX  = "6d6f6e6f-3432-4c4b-8000-35a7c10e0003"
WINDOW = 12288        # 기기가 답하지 않은 채로 이보다 많이 보내면 안 된다 (rf_cmd.h RF_LINK_WINDOW)


class BleTransport:
  def __init__(self, timeout=10):
    try:
      from bleak import BleakClient, BleakScanner
    except ImportError:
      sys.exit("bleak 이 없다: uv run --python 3.12 --with bleak --with pyserial python tools/...")
    self.q    = queue.Queue()
    self.loop = asyncio.new_event_loop()
    threading.Thread(target=self.loop.run_forever, daemon=True).start()

    async def connect():
      d = await BleakScanner.find_device_by_filter(lambda d, ad: SVC in ad.service_uuids, timeout=timeout)
      if d is None:
        return None
      c = BleakClient(d)
      await c.connect()
      await c.start_notify(TX, lambda _, b: self.q.put(bytes(b)))
      return c
    self.c = self._run(connect())
    if self.c is None:
      sys.exit("BLE 로 기기를 찾지 못했다 (기기의 무선이 꺼져 있나: CLI `rf link on`)")
    self.chunk = min(244, self.c.mtu_size - 3)

  def _run(self, coro):
    return asyncio.run_coroutine_threadsafe(coro, self.loop).result()

  def write(self, b):
    async def send():
      for i in range(0, len(b), self.chunk):
        await self.c.write_gatt_char(RX, b[i:i + self.chunk], response=False)
    self._run(send())

  def read(self, n):
    try:
      out = self.q.get(timeout=0.05)
    except queue.Empty:
      if not self.c.is_connected:
        sys.exit("BLE 연결이 끊겼다")
      return b""
    while not self.q.empty():
      out += self.q.get()
    return out

  def close(self):
    self._run(self.c.disconnect())
