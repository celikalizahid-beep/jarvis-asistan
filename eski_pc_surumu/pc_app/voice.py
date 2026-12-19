"""Metni JARVIS sesine cevirir.

Motorlar:
  gemini : Gemini TTS (ses tonu talimatla yonlendirilebilir, Turkce destekli)
  edge   : Microsoft Edge neural sesleri (ucretsiz, API anahtari gerekmez)
Gemini TTS hata verirse otomatik olarak edge'e duser. Ardindan JARVIS efekti uygulanir.
"""
import logging
import re

import edge_tts
import numpy as np
from google import genai
from google.genai import types

import audio
from config import CFG

log = logging.getLogger("voice")


def clean_for_speech(text: str) -> str:
    text = re.sub(r"```.*?```", " ", text, flags=re.S)
    text = re.sub(r"https?://\S+", "bağlantı", text)
    text = re.sub(r"[*_#`>|]+", "", text)
    text = re.sub(r"\s+", " ", text)
    return text.strip()


class Voice:
    def __init__(self, client: genai.Client | None):
        self.client = client
        self.engine = CFG.tts_engine.lower()

    async def synth(self, text: str) -> np.ndarray:
        text = clean_for_speech(text)
        if not text:
            return np.zeros(0, np.int16)
        pcm = None
        if self.engine == "gemini" and self.client is not None:
            try:
                pcm = await self._gemini(text)
            except Exception as e:  # noqa: BLE001
                log.warning("Gemini TTS hatasi, Edge sesine geciliyor: %s", e)
        if pcm is None:
            pcm = await self._edge(text)
        return audio.jarvis_fx(pcm, CFG.fx_amount)

    async def _gemini(self, text: str) -> np.ndarray:
        resp = await self.client.aio.models.generate_content(
            model=CFG.tts_model,
            contents=f"{CFG.tts_style}\n{text}",
            config=types.GenerateContentConfig(
                response_modalities=["AUDIO"],
                speech_config=types.SpeechConfig(
                    voice_config=types.VoiceConfig(
                        prebuilt_voice_config=types.PrebuiltVoiceConfig(voice_name=CFG.tts_voice)
                    )
                ),
            ),
        )
        for part in resp.candidates[0].content.parts:
            if part.inline_data and part.inline_data.data:
                mime = part.inline_data.mime_type or ""
                data = part.inline_data.data
                if "wav" in mime or data[:4] == b"RIFF":
                    return audio.decode_any(data)
                m = re.search(r"rate=(\d+)", mime)
                return audio.raw_pcm_to(data, int(m.group(1)) if m else 24000)
        raise RuntimeError("TTS yanıtında ses yok")

    async def _edge(self, text: str) -> np.ndarray:
        com = edge_tts.Communicate(text, CFG.edge_voice, rate=CFG.edge_rate, pitch=CFG.edge_pitch)
        mp3 = bytearray()
        async for chunk in com.stream():
            if chunk["type"] == "audio":
                mp3 += chunk["data"]
        return audio.decode_any(bytes(mp3))
