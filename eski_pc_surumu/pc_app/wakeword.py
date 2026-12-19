"""'Hey Jarvis' uyandirma kelimesi (istege bagli, openwakeword ile yerel calisir)."""
import logging

import numpy as np

log = logging.getLogger("wake")


class WakeWord:
    FRAME = 1280  # 80 ms @ 16 kHz

    def __init__(self, threshold: float = 0.5):
        from openwakeword.model import Model  # pip install openwakeword
        from openwakeword.utils import download_models

        self.threshold = threshold
        try:
            self.model = Model(wakeword_models=["hey_jarvis"], inference_framework="onnx")
        except Exception:  # noqa: BLE001 - modeller henuz indirilmemis
            log.info("openwakeword modelleri indiriliyor...")
            download_models(["hey_jarvis"])
            self.model = Model(wakeword_models=["hey_jarvis"], inference_framework="onnx")
        self.buf = np.zeros(0, np.int16)

    def feed(self, pcm: np.ndarray) -> bool:
        self.buf = np.concatenate([self.buf, pcm.astype(np.int16)])
        hit = False
        while len(self.buf) >= self.FRAME:
            chunk, self.buf = self.buf[:self.FRAME], self.buf[self.FRAME:]
            scores = self.model.predict(chunk)
            if scores and max(scores.values()) >= self.threshold:
                hit = True
        if hit:
            self.reset()
        return hit

    def reset(self):
        self.buf = np.zeros(0, np.int16)
        try:
            self.model.reset()
        except Exception:  # noqa: BLE001
            pass
