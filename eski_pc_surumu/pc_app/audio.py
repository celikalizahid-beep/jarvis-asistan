"""Ses yardimcilari: WAV, yeniden ornekleme, normalizasyon, JARVIS efekti, VAD."""
import io
import wave

import miniaudio
import numpy as np

SR = 16000  # sistem genelinde ornekleme hizi


def to_wav(pcm: np.ndarray, sr: int = SR) -> bytes:
    buf = io.BytesIO()
    with wave.open(buf, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(sr)
        w.writeframes(pcm.astype(np.int16).tobytes())
    return buf.getvalue()


def decode_any(data: bytes, sr: int = SR) -> np.ndarray:
    """MP3/WAV/FLAC/OGG -> mono int16 @ sr (miniaudio ile, ffmpeg gerekmez)."""
    snd = miniaudio.decode(data, output_format=miniaudio.SampleFormat.SIGNED16,
                           nchannels=1, sample_rate=sr)
    return np.frombuffer(snd.samples, dtype=np.int16).copy()


def raw_pcm_to(pcm_bytes: bytes, src_sr: int, sr: int = SR) -> np.ndarray:
    """Ham 16 bit mono PCM'i (or. Gemini TTS 24 kHz) hedef hiza cevirir."""
    if src_sr == sr:
        return np.frombuffer(pcm_bytes, dtype=np.int16).copy()
    return decode_any(to_wav(np.frombuffer(pcm_bytes, dtype=np.int16), src_sr), sr)


def normalize(pcm: np.ndarray, peak: float = 0.9) -> np.ndarray:
    x = pcm.astype(np.float32)
    x -= x.mean() if len(x) else 0
    m = np.max(np.abs(x)) if len(x) else 0
    if m < 1:
        return pcm.astype(np.int16)
    x *= (peak * 32767) / m
    return np.clip(x, -32768, 32767).astype(np.int16)


def rms(pcm: np.ndarray) -> float:
    if len(pcm) == 0:
        return 0.0
    x = pcm.astype(np.float32)
    return float(np.sqrt(np.mean(x * x)))


def jarvis_fx(pcm: np.ndarray, amount: float = 0.6, sr: int = SR) -> np.ndarray:
    """Sese 'yapay zeka' karakteri verir:
    - kisa metalik tarak filtresi (flanger benzeri renk)
    - hafif 'oda/kask' yankisi
    - kucuk hoparlor icin bas kesme + yumusak limitleyici
    """
    if amount <= 0 or len(pcm) == 0:
        return pcm
    x = pcm.astype(np.float32) / 32768.0
    y = x.copy()

    # 1) metalik renk: 4-6 ms gecikmeli kopyalar
    for ms, g in ((4.3, 0.35), (6.1, -0.22)):
        d = int(sr * ms / 1000)
        y[d:] += amount * g * x[:-d]

    # 2) kisa yanki (erken yansimalar)
    wet = np.zeros_like(y)
    for ms, g in ((23, 0.22), (37, 0.16), (53, 0.11), (79, 0.07), (113, 0.04)):
        d = int(sr * ms / 1000)
        wet[d:] += g * y[:-d]
    y = y + amount * wet

    # 3) bas kesme (~150 Hz, tek kutuplu) -> kucuk hoparlorde bogukluk olmasin
    a = np.exp(-2 * np.pi * 150 / sr)
    hp = np.empty_like(y)
    prev_x = prev_y = 0.0
    # vektorlestirilmis IIR yerine scipy'siz basit dongu: konusma icin yeterince hizli
    for i, v in enumerate(y.tolist()):
        prev_y = a * (prev_y + v - prev_x)
        prev_x = v
        hp[i] = prev_y
    y = (1 - amount) * y + amount * hp

    # 4) normalize + yumusak limitleyici
    m = np.max(np.abs(y)) or 1.0
    y = np.tanh(1.6 * y / m) / np.tanh(1.6) * 0.95

    # sona kucuk bir sessizlik (yanki kuyrugu kesilmesin)
    y = np.concatenate([y, np.zeros(int(sr * 0.12), dtype=np.float32)])
    return (y * 32767).astype(np.int16)


class Vad:
    """Enerji tabanli konusma algilayici (uyarlanir gurultu tabani)."""

    def __init__(self, sr=SR, start_factor=3.0, min_rms=300.0,
                 end_silence=0.9, max_len=15.0, no_speech_timeout=7.0):
        self.sr = sr
        self.start_factor = start_factor
        self.min_rms = min_rms
        self.end_silence = end_silence
        self.max_len = max_len
        self.no_speech_timeout = no_speech_timeout
        self.noise = 200.0
        self.reset()

    def reset(self):
        self.buf = []
        self.pre = []          # konusma baslamadan onceki 300 ms
        self.speaking = False
        self.silence = 0.0
        self.total = 0.0
        self.waited = 0.0

    def feed(self, frame: np.ndarray):
        """Doner: None (devam), 'done' (cumle bitti), 'timeout' (kimse konusmadi)."""
        dur = len(frame) / self.sr
        level = rms(frame)
        thr = max(self.noise * self.start_factor, self.min_rms)
        if not self.speaking:
            self.waited += dur
            self.noise = 0.95 * self.noise + 0.05 * level if level < thr else self.noise
            self.pre.append(frame)
            if sum(len(f) for f in self.pre) > self.sr * 0.3:
                self.pre.pop(0)
            if level > thr:
                self.speaking = True
                self.buf = list(self.pre)
                self.total = sum(len(f) for f in self.buf) / self.sr
            elif self.waited > self.no_speech_timeout:
                return "timeout"
            return None
        self.buf.append(frame)
        self.total += dur
        self.silence = self.silence + dur if level < thr * 0.7 else 0.0
        if self.silence >= self.end_silence or self.total >= self.max_len:
            return "done"
        return None

    def audio(self) -> np.ndarray:
        return np.concatenate(self.buf) if self.buf else np.zeros(0, np.int16)
