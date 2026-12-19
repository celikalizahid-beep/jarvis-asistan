"""ESP32S3 ile Bluetooth Low Energy baglantisi (bleak).

Not: ESP32-S3 yalnizca BLE destekler (klasik Bluetooth / A2DP yok). Bu yuzden
ses ve fotograf kendi kucuk protokolumuzle, ADPCM sikistirilmis olarak tasinir.
"""
import asyncio
import logging
import struct
from typing import Callable, Optional

import numpy as np
from bleak import BleakClient, BleakScanner

import adpcm

log = logging.getLogger("ble")

SVC_UUID = "a7c3e000-4a52-5653-9f00-6a6172766973"
TX_UUID = "a7c3e001-4a52-5653-9f00-6a6172766973"  # ESP -> PC notify
RX_UUID = "a7c3e002-4a52-5653-9f00-6a6172766973"  # PC -> ESP write

# ESP -> PC
P_AUDIO_START, P_AUDIO_DATA, P_AUDIO_END = 0x01, 0x02, 0x03
P_IMG_START, P_IMG_DATA, P_IMG_END, P_IMG_ERROR = 0x10, 0x11, 0x12, 0x13
P_LOG, P_PLAY_DONE, P_HELLO = 0x20, 0x21, 0x22
# PC -> ESP
C_PLAY_START, C_PLAY_DATA, C_PLAY_END, C_PLAY_STOP = 0x81, 0x82, 0x83, 0x84
C_CAPTURE, C_MIC_ON, C_MIC_OFF, C_VOLUME = 0x90, 0x91, 0x92, 0xA1


class JarvisLink:
    def __init__(self, name: str):
        self.name = name
        self.client: Optional[BleakClient] = None
        self.connected = False
        self.camera_ok = False
        self.payload = 19  # bir pakete sigan veri (MTU - 3 - 1 bayt tip)

        # Geri cagirmalar (core tarafindan atanir)
        self.on_status: Callable[[str], None] = lambda s: None
        self.on_audio_start: Callable[[int], None] = lambda src: None
        self.on_audio_frame: Callable[[np.ndarray], None] = lambda pcm: None
        self.on_audio_end: Callable[[], None] = lambda: None
        self.on_log: Callable[[str], None] = lambda s: None

        self._dec = adpcm.AdpcmState()
        self._img = bytearray()
        self._img_future: Optional[asyncio.Future] = None
        self._play_done: Optional[asyncio.Event] = None
        self._write_lock = asyncio.Lock()
        self._stop = False

    # ------------------------------------------------------------ baglanti
    async def run_forever(self):
        """Cihazi bulur, baglanir; koparsa yeniden dener."""
        self._play_done = asyncio.Event()
        last_err = None
        while not self._stop:
            try:
                if last_err is None:
                    self.on_status("searching")
                dev = await BleakScanner.find_device_by_filter(
                    lambda d, ad: (d.name == self.name)
                    or (SVC_UUID in [u.lower() for u in ad.service_uuids]),
                    timeout=8.0,
                )
                if last_err is not None:  # tarama calisti -> onceki hata gecti
                    last_err = None
                    self.on_status("searching")
                if dev is None:
                    continue
                self.on_status("connecting")
                disconnected = asyncio.Event()
                async with BleakClient(dev, disconnected_callback=lambda c: disconnected.set(),
                                       timeout=20) as client:
                    self.client = client
                    await asyncio.sleep(0.5)  # MTU anlasmasi icin kisa bekleme
                    mtu = client.mtu_size or 23
                    self.payload = max(19, min(mtu, 512) - 3 - 1)
                    await client.start_notify(TX_UUID, self._on_notify)
                    self.connected = True
                    log.info("Baglandi %s, MTU=%s", dev.address, mtu)
                    self.on_status("connected")
                    await disconnected.wait()
            except asyncio.CancelledError:
                raise
            except Exception as e:  # noqa: BLE001
                msg = str(e)
                if "powered on" in msg.lower() or "not available" in msg.lower():
                    msg = "Bilgisayarın Bluetooth'u kapalı. Açınca otomatik bağlanacağım."
                if msg != last_err:  # ayni hatayi tekrar tekrar yazma
                    last_err = msg
                    log.warning("BLE: %s", msg)
                    self.on_log(f"BLE: {msg}")
                    self.on_status("bt_off" if "kapalı" in msg else "error")
                await asyncio.sleep(4)
            finally:
                if self.connected:
                    self.on_status("disconnected")
                self.connected = False
                self.client = None
                if self._play_done:
                    self._play_done.set()
                if self._img_future and not self._img_future.done():
                    self._img_future.set_exception(ConnectionError("Bağlantı koptu"))

    async def close(self):
        self._stop = True
        if self.client:
            try:
                await self.client.disconnect()
            except Exception:  # noqa: BLE001
                pass

    # ------------------------------------------------------------ gelen paketler
    def _on_notify(self, _char, data: bytearray):
        if not data:
            return
        t, body = data[0], bytes(data[1:])
        if t == P_AUDIO_DATA:
            self.on_audio_frame(adpcm.decode(self._dec, body))
        elif t == P_AUDIO_START:
            self._dec.reset()
            self.on_audio_start(body[0] if body else 0)
        elif t == P_AUDIO_END:
            self.on_audio_end()
        elif t == P_IMG_START:
            self._img = bytearray()
        elif t == P_IMG_DATA:
            self._img += body
        elif t == P_IMG_END:
            if self._img_future and not self._img_future.done():
                self._img_future.set_result(bytes(self._img))
        elif t == P_IMG_ERROR:
            if self._img_future and not self._img_future.done():
                self._img_future.set_exception(RuntimeError("Kamera fotoğraf çekemedi"))
        elif t == P_PLAY_DONE:
            if self._play_done:
                self._play_done.set()
        elif t == P_HELLO:
            self.camera_ok = len(body) > 1 and body[1] == 1
            self.on_log(f"ESP32 hazır (kamera: {'var' if self.camera_ok else 'YOK'}, "
                        f"PSRAM tamponu: {'var' if len(body) > 2 and body[2] else 'YOK'})")
        elif t == P_LOG:
            self.on_log("ESP32: " + body.decode("utf-8", "replace"))

    # ------------------------------------------------------------ komutlar
    async def _send(self, cmd: int, body: bytes = b"", response: bool = False):
        if not (self.connected and self.client):
            raise ConnectionError("ESP32 bağlı değil")
        async with self._write_lock:
            await self.client.write_gatt_char(RX_UUID, bytes([cmd]) + body, response=response)

    async def mic(self, on: bool):
        await self._send(C_MIC_ON if on else C_MIC_OFF, response=True)

    async def set_volume(self, pct: int):
        await self._send(C_VOLUME, bytes([max(0, min(100, int(pct)))]), response=True)

    async def stop_playback(self):
        await self._send(C_PLAY_STOP, response=True)

    async def capture(self, frame_size: int = 0, timeout: float = 20.0) -> bytes:
        loop = asyncio.get_running_loop()
        self._img_future = loop.create_future()
        await self._send(C_CAPTURE, bytes([frame_size]), response=True)
        return await asyncio.wait_for(self._img_future, timeout)

    async def play(self, pcm: np.ndarray, sr: int = 16000, wait: bool = True):
        """16 bit mono PCM'i ADPCM'e cevirip ESP32 hoparlorune gonderir."""
        data = adpcm.encode(adpcm.AdpcmState(), pcm)
        self._play_done.clear()
        await self._send(C_PLAY_START, struct.pack("<I", sr), response=True)
        n = self.payload
        for i in range(0, len(data), n):
            # her 32 pakette bir onayli yazma: akis kontrolu
            await self._send(C_PLAY_DATA, data[i:i + n], response=(i // n) % 32 == 31)
        await self._send(C_PLAY_END, response=True)
        if wait:
            duration = len(pcm) / sr
            try:
                await asyncio.wait_for(self._play_done.wait(), duration + 8)
            except asyncio.TimeoutError:
                log.warning("PLAY_DONE gelmedi")
