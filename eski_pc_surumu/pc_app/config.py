"""Ayarlar: .env dosyasindan okunur (bkz. .env.example)."""
import os
from dataclasses import dataclass
from pathlib import Path

from dotenv import load_dotenv

APP_DIR = Path(__file__).resolve().parent
load_dotenv(APP_DIR / ".env")


def _bool(name: str, default: bool) -> bool:
    v = os.getenv(name)
    if v is None or v.strip() == "":
        return default
    return v.strip().lower() in ("1", "true", "yes", "evet", "on")


def _str(name: str, default: str) -> str:
    v = os.getenv(name)
    return default if v is None or v.strip() == "" else v.strip()


@dataclass
class Config:
    api_key: str = _str("GEMINI_API_KEY", "")
    model: str = _str("GEMINI_MODEL", "gemini-flash-latest")
    thinking_level: str = _str("GEMINI_THINKING_LEVEL", "low")  # bos -> modelin varsayilani
    show_transcript: bool = _bool("SHOW_TRANSCRIPT", True)

    tts_engine: str = _str("TTS_ENGINE", "gemini")  # gemini | edge
    tts_model: str = _str("GEMINI_TTS_MODEL", "gemini-3.8-flash-lite-tts")
    tts_voice: str = _str("GEMINI_TTS_VOICE", "Charon")
    tts_style: str = _str(
        "GEMINI_TTS_STYLE",
        "Sakin, kendinden emin, kibar ve hafif esprili bir yapay zeka uşağı gibi; "
        "net, akıcı ve orta hızda konuş:",
    )
    edge_voice: str = _str("EDGE_VOICE", "tr-TR-AhmetNeural")
    edge_rate: str = _str("EDGE_RATE", "+4%")
    edge_pitch: str = _str("EDGE_PITCH", "-6Hz")
    fx_amount: float = float(_str("JARVIS_FX", "0.6"))  # 0 = efektsiz, 1 = guclu

    ble_name: str = _str("BLE_NAME", "JARVIS-S3")
    speaker_volume: int = int(_str("SPEAKER_VOLUME", "70"))
    wake_word: bool = _bool("WAKE_WORD", False)
    wake_threshold: float = float(_str("WAKE_THRESHOLD", "0.5"))
    camera_frame: str = _str("CAMERA_FRAME", "VGA")  # QVGA | CIF | HVGA | VGA | SVGA

    user_title: str = _str("USER_TITLE", "efendim")


CFG = Config()

# esp32-camera framesize_t degerleri
FRAME_SIZES = {"QVGA": 6, "CIF": 8, "HVGA": 9, "VGA": 10, "SVGA": 11}
