"""IMA ADPCM (4 bit). ESP32 tarafindaki adpcm.h ile birebir ayni algoritma."""
import numpy as np

_STEP = [
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
    253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
    3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442,
    11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767,
]
_INDEX = [-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8]


class AdpcmState:
    __slots__ = ("predictor", "index")

    def __init__(self):
        self.reset()

    def reset(self):
        self.predictor = 0
        self.index = 0


def _decode_nibble(st: AdpcmState, code: int) -> int:
    step = _STEP[st.index]
    diff = step >> 3
    if code & 4:
        diff += step
    if code & 2:
        diff += step >> 1
    if code & 1:
        diff += step >> 2
    p = st.predictor - diff if code & 8 else st.predictor + diff
    st.predictor = 32767 if p > 32767 else (-32768 if p < -32768 else p)
    i = st.index + _INDEX[code]
    st.index = 0 if i < 0 else (88 if i > 88 else i)
    return st.predictor


def decode(st: AdpcmState, data: bytes) -> np.ndarray:
    """ADPCM baytlari -> int16 ornekler (her bayt 2 ornek, once dusuk nibble)."""
    out = np.empty(len(data) * 2, dtype=np.int16)
    j = 0
    for b in data:
        out[j] = _decode_nibble(st, b & 0x0F)
        out[j + 1] = _decode_nibble(st, b >> 4)
        j += 2
    return out


def encode(st: AdpcmState, pcm: np.ndarray) -> bytes:
    """int16 ornekler -> ADPCM baytlari."""
    samples = pcm.astype(np.int32).tolist()
    if len(samples) % 2:
        samples.append(0)
    out = bytearray(len(samples) // 2)
    step_tbl, idx_tbl = _STEP, _INDEX
    pred, index = st.predictor, st.index
    for k in range(0, len(samples), 2):
        byte = 0
        for shift in (0, 4):
            step = step_tbl[index]
            diff = samples[k + (shift >> 2)] - pred
            code = 0
            if diff < 0:
                code = 8
                diff = -diff
            # kodlayici + yerel cozumleme (ayni tahmin degeri)
            vpdiff = step >> 3
            if diff >= step:
                code |= 4
                diff -= step
                vpdiff += step
            step >>= 1
            if diff >= step:
                code |= 2
                diff -= step
                vpdiff += step
            step >>= 1
            if diff >= step:
                code |= 1
                vpdiff += step
            pred = pred - vpdiff if code & 8 else pred + vpdiff
            if pred > 32767:
                pred = 32767
            elif pred < -32768:
                pred = -32768
            index += idx_tbl[code]
            if index < 0:
                index = 0
            elif index > 88:
                index = 88
            byte |= code << shift
        out[k // 2] = byte
    st.predictor, st.index = pred, index
    return bytes(out)
