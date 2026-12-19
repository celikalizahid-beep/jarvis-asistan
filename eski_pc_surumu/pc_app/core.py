"""JARVIS cekirdegi: mikrofon -> Gemini -> ses -> hoparlor akisini yonetir.

Arayuzden bagimsizdir; olaylari `ui(event, payload)` ile bildirir.
ESP32 bagli degilse bilgisayarin mikrofonu ve hoparloru kullanilir (test icin).
"""
import asyncio
import logging
from typing import Callable

import numpy as np
from google.genai import types

import audio
import pc_tools
from ble_link import JarvisLink
from brain import Brain, now_text
from config import CFG, FRAME_SIZES
from voice import Voice

log = logging.getLogger("core")

IDLE, LISTENING, THINKING, SPEAKING = "idle", "listening", "thinking", "speaking"


class Core:
    def __init__(self, ui: Callable[[str, object], None]):
        self.ui = ui
        self.loop: asyncio.AbstractEventLoop | None = None
        self.link = JarvisLink(CFG.ble_name)
        self.brain: Brain | None = None
        self.voice: Voice | None = None
        self.state = IDLE
        self.wake = None
        self.wake_enabled = False
        self.vad = audio.Vad()
        self.button_rec: list[np.ndarray] | None = None
        self._work = asyncio.Lock()
        self._mic_on = False
        self._pc_stream = None
        self._greeted = False
        self._volume = CFG.speaker_volume

    # ------------------------------------------------------------ baslatma
    async def start(self):
        self.loop = asyncio.get_running_loop()
        try:
            self.brain = Brain(self._run_tool)
            self.voice = Voice(self.brain.client)
        except Exception as e:  # noqa: BLE001
            self.ui("log", f"HATA: {e}")
            self.voice = Voice(None)
        l = self.link
        l.on_status = self._on_link_status
        l.on_audio_start = self._on_audio_start
        l.on_audio_frame = self._on_frame
        l.on_audio_end = self._on_audio_end
        l.on_log = lambda s: self.ui("log", s)
        if CFG.wake_word:
            await self.set_wake(True)
        asyncio.create_task(l.run_forever())

    def _set_state(self, s: str):
        self.state = s
        self.ui("state", s)

    def _on_link_status(self, s: str):
        self.ui("link", s)
        if s == "connected":
            asyncio.create_task(self._after_connect())
        elif s == "disconnected":
            self._mic_on = False
            asyncio.create_task(self._sync_mic())

    async def _after_connect(self):
        await asyncio.sleep(0.5)
        try:
            await self.link.set_volume(self._volume)
        except Exception:  # noqa: BLE001
            pass
        self._stop_pc_mic()
        self._mic_on = False
        await self._sync_mic()
        if not self._greeted:
            self._greeted = True
            await self.say(f"Tüm sistemler çevrimiçi, {CFG.user_title}.")

    # ------------------------------------------------------------ mikrofon yonetimi
    def _mic_needed(self) -> bool:
        return self.wake_enabled or self.state == LISTENING

    async def _sync_mic(self):
        need = self._mic_needed()
        if self.link.connected:
            if need != self._mic_on:
                try:
                    await self.link.mic(need)
                    self._mic_on = need
                except Exception as e:  # noqa: BLE001
                    log.warning("mic komutu: %s", e)
        else:
            if need:
                self._start_pc_mic()
            else:
                self._stop_pc_mic()

    def _start_pc_mic(self):
        if self._pc_stream is not None:
            return
        try:
            import sounddevice as sd
        except ImportError:
            self.ui("log", "PC mikrofonu için 'sounddevice' kurulu değil.")
            return

        def cb(indata, frames, t, status):  # ses surucusu thread'i
            frame = indata[:, 0].copy()
            self.loop.call_soon_threadsafe(self._on_frame, frame)

        self._pc_stream = sd.InputStream(samplerate=audio.SR, channels=1, dtype="int16",
                                         blocksize=512, callback=cb)
        self._pc_stream.start()
        self.ui("log", "ESP32 bağlı değil: bilgisayar mikrofonu kullanılıyor.")

    def _stop_pc_mic(self):
        if self._pc_stream is not None:
            self._pc_stream.stop()
            self._pc_stream.close()
            self._pc_stream = None

    async def set_wake(self, on: bool):
        if on and self.wake is None:
            try:
                from wakeword import WakeWord
                self.wake = await asyncio.to_thread(WakeWord, CFG.wake_threshold)
            except Exception as e:  # noqa: BLE001
                self.ui("log", f"Uyandırma kelimesi açılamadı ({e}). 'pip install openwakeword' gerekli.")
                self.ui("wake", False)
                return
        self.wake_enabled = on
        self.ui("wake", on)
        self.ui("log", "'Hey Jarvis' dinleniyor." if on else "Uyandırma kelimesi kapalı.")
        await self._sync_mic()

    # ------------------------------------------------------------ ses akisi
    def _on_audio_start(self, source: int):
        if source == 0:  # ESP32 dugmesi basildi (bas-konus)
            self.button_rec = []
            self._set_state(LISTENING)

    def _on_audio_end(self):
        if self.button_rec is not None:
            pcm = np.concatenate(self.button_rec) if self.button_rec else np.zeros(0, np.int16)
            self.button_rec = None
            self._set_state(THINKING)
            asyncio.create_task(self.handle_audio(pcm))

    def _on_frame(self, pcm: np.ndarray):
        self.ui("level", min(1.0, audio.rms(pcm) / 4000))
        if self.button_rec is not None:
            self.button_rec.append(pcm)
            return
        if self.state == LISTENING:
            r = self.vad.feed(pcm)
            if r == "done":
                self._set_state(THINKING)  # ayni cumle iki kez gonderilmesin
                asyncio.create_task(self.handle_audio(self.vad.audio()))
            elif r == "timeout":
                self.ui("log", "Konuşma algılanmadı.")
                self._set_state(IDLE)
                asyncio.create_task(self._sync_mic())
        elif self.state == IDLE and self.wake_enabled and self.wake is not None:
            if self.wake.feed(pcm):
                self.ui("log", "Hey Jarvis algılandı.")
                self.listen()

    def listen(self):
        """Arayuzdeki 'Dinle' dugmesi veya uyandirma kelimesi."""
        if self.state not in (IDLE,):
            return
        self.vad.reset()
        self._set_state(LISTENING)
        asyncio.create_task(self._sync_mic())

    # ------------------------------------------------------------ islem
    async def handle_audio(self, pcm: np.ndarray):
        if len(pcm) < audio.SR * 0.4 or audio.rms(pcm) < 80:
            self.ui("log", "Ses çok kısa ya da çok sessizdi.")
            self._set_state(IDLE)
            await self._sync_mic()
            return
        wav = audio.to_wav(audio.normalize(pcm))
        await self._process(wav=wav)

    async def handle_text(self, text: str):
        self.ui("user", text)
        await self._process(text=text)

    async def _process(self, text: str | None = None, wav: bytes | None = None):
        if not self.brain:
            self.ui("log", "Gemini hazır değil (API anahtarını kontrol edin).")
            self._set_state(IDLE)
            return
        async with self._work:
            self._set_state(THINKING)
            await self._sync_mic()
            try:
                tr_task = None
                if wav and CFG.show_transcript:
                    tr_task = asyncio.create_task(self._show_transcript(wav))
                reply = await self.brain.ask(text=text, wav=wav,
                                             on_tool=lambda n, a: self.ui("tool", f"{n} {a or ''}"))
                if tr_task:
                    await tr_task
                self.ui("jarvis", reply)
                await self.say(reply, locked=True)
            except Exception as e:  # noqa: BLE001
                log.exception("islem hatasi")
                self.ui("log", f"Hata: {e}")
                await self.say(f"Üzgünüm {CFG.user_title}, bir sorunla karşılaştım.", locked=True)
            finally:
                self._set_state(IDLE)
                if self.wake:
                    self.wake.reset()
                await self._sync_mic()

    async def _show_transcript(self, wav: bytes):
        try:
            t = await self.brain.transcribe(wav)
            self.ui("user", f"🎤 {t}")
        except Exception as e:  # noqa: BLE001
            log.warning("transkript: %s", e)

    async def say(self, text: str, locked: bool = False):
        if not locked:
            async with self._work:
                return await self.say(text, locked=True)
        self._set_state(SPEAKING)
        try:
            pcm = await self.voice.synth(text)
            if len(pcm) == 0:
                return
            if self.link.connected:
                await self.link.play(pcm, audio.SR)
            else:
                import sounddevice as sd
                sd.play(pcm, audio.SR)
                await asyncio.to_thread(sd.wait)
        except Exception as e:  # noqa: BLE001
            log.exception("seslendirme")
            self.ui("log", f"Seslendirme hatası: {e}")
        finally:
            self._set_state(IDLE)

    async def stop_speaking(self):
        if self.link.connected:
            try:
                await self.link.stop_playback()
            except Exception:  # noqa: BLE001
                pass
        else:
            try:
                import sounddevice as sd
                sd.stop()
            except Exception:  # noqa: BLE001
                pass

    async def set_volume(self, pct: int):
        self._volume = pct
        if self.link.connected:
            await self.link.set_volume(pct)

    def reset_memory(self):
        if self.brain:
            self.brain.reset()
            self.ui("log", "Konuşma hafızası temizlendi.")

    # ------------------------------------------------------------ araclar
    async def _run_tool(self, name: str, args: dict) -> tuple[dict, list]:
        if name == "take_photo":
            if not self.link.connected:
                return {"ok": False, "error": "Kamera bağlı değil"}, []
            jpeg = await self.link.capture(FRAME_SIZES.get(CFG.camera_frame.upper(), 0))
            self.ui("image", jpeg)
            return {"ok": True, "note": "Fotoğraf ektedir."}, [
                types.Part.from_bytes(data=jpeg, mime_type="image/jpeg"),
                types.Part.from_text(text="Kameradan az önce çekilen fotoğraf."),
            ]
        if name == "open_website":
            return pc_tools.open_website(args.get("url", "")), []
        if name == "search_web":
            return pc_tools.search_web(args.get("query", "")), []
        if name == "open_application":
            return pc_tools.open_application(args.get("name", "")), []
        if name == "media_control":
            return pc_tools.media_control(args.get("action", "")), []
        if name == "set_speaker_volume":
            lvl = int(args.get("level", 70))
            await self.set_volume(lvl)
            self.ui("volume", lvl)
            return {"ok": True, "level": lvl}, []
        if name == "get_datetime":
            return now_text(), []
        return {"ok": False, "error": "bilinmeyen araç"}, []

    async def snapshot(self):
        """Arayuzdeki kamera dugmesi: sadece fotografi gosterir."""
        try:
            jpeg = await self.link.capture(FRAME_SIZES.get(CFG.camera_frame.upper(), 0))
            self.ui("image", jpeg)
        except Exception as e:  # noqa: BLE001
            self.ui("log", f"Fotoğraf alınamadı: {e}")
