// IMA ADPCM (4 bit / ornek). 16 bit PCM'i 4:1 sikistirir.
// BLE hizi sinirli oldugu icin ses her iki yonde de bu formatta tasinir.
// Paketleme: her bayt 2 ornek, once dusuk nibble.
#pragma once
#include <stdint.h>
#include <stddef.h>

static const int16_t ADPCM_STEP[89] = {
  7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
  50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
  253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
  1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
  3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442,
  11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
  32767};
static const int8_t ADPCM_INDEX[16] = {-1, -1, -1, -1, 2, 4, 6, 8,
                                       -1, -1, -1, -1, 2, 4, 6, 8};

struct AdpcmState {
  int predictor = 0;
  int index = 0;
  void reset() { predictor = 0; index = 0; }
};

static inline int16_t adpcmDecodeNibble(AdpcmState &s, uint8_t code) {
  int step = ADPCM_STEP[s.index];
  int diff = step >> 3;
  if (code & 4) diff += step;
  if (code & 2) diff += step >> 1;
  if (code & 1) diff += step >> 2;
  if (code & 8) s.predictor -= diff; else s.predictor += diff;
  if (s.predictor > 32767) s.predictor = 32767;
  if (s.predictor < -32768) s.predictor = -32768;
  s.index += ADPCM_INDEX[code];
  if (s.index < 0) s.index = 0;
  if (s.index > 88) s.index = 88;
  return (int16_t)s.predictor;
}

static inline uint8_t adpcmEncodeSample(AdpcmState &s, int16_t sample) {
  int step = ADPCM_STEP[s.index];
  int diff = (int)sample - s.predictor;
  uint8_t code = 0;
  if (diff < 0) { code = 8; diff = -diff; }
  if (diff >= step) { code |= 4; diff -= step; }
  step >>= 1;
  if (diff >= step) { code |= 2; diff -= step; }
  step >>= 1;
  if (diff >= step) { code |= 1; }
  adpcmDecodeNibble(s, code);  // tahminciyi kod cozucuyle ayni sekilde guncelle
  return code;
}

// n ornek (cift sayi) -> n/2 bayt
static inline size_t adpcmEncode(AdpcmState &s, const int16_t *pcm, size_t n, uint8_t *out) {
  size_t o = 0;
  for (size_t i = 0; i + 1 < n; i += 2) {
    uint8_t lo = adpcmEncodeSample(s, pcm[i]);
    uint8_t hi = adpcmEncodeSample(s, pcm[i + 1]);
    out[o++] = lo | (hi << 4);
  }
  return o;
}
