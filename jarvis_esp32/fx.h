// JARVIS ses efekti, "film" ayari (akis halinde, ornek ornek).
// Zincir: bas kesme -> varlik/parlaklik EQ -> ikizleme (hafif chorus) -> metalik renk
//         -> kisa oda yansimalari -> ust kesme -> otomatik kazanc + yumusak kirpma.
// Ses parca parca gelirken uygulanir; cevap tamamen inmeden calmaya baslanabilir.
// Bilgisayarda dinlenen ornekle (fx_1_film.wav) ayni hesap.
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct Biquad {
  float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
  void set(float B0, float B1, float B2, float A0, float A1, float A2) {
    b0 = B0 / A0; b1 = B1 / A0; b2 = B2 / A0; a1 = A1 / A0; a2 = A2 / A0;
    x1 = x2 = y1 = y2 = 0;
  }
  // RBJ ses EQ tarifleri
  void highpass(float f, int sr, float q = 0.7071f) {
    float w = 2 * (float)M_PI * f / sr, c = cosf(w), al = sinf(w) / (2 * q);
    set((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al);
  }
  void lowpass(float f, int sr, float q = 0.7071f) {
    float w = 2 * (float)M_PI * f / sr, c = cosf(w), al = sinf(w) / (2 * q);
    set((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + al, -2 * c, 1 - al);
  }
  void peak(float f, int sr, float q, float gdb) {
    float w = 2 * (float)M_PI * f / sr, c = cosf(w), al = sinf(w) / (2 * q), A = powf(10, gdb / 40);
    set(1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
  }
  void highshelf(float f, int sr, float gdb) {
    float w = 2 * (float)M_PI * f / sr, c = cosf(w), al = sinf(w) / (2 * 0.7071f), A = powf(10, gdb / 40);
    float sq = 2 * sqrtf(A) * al;
    set(A * ((A + 1) + (A - 1) * c + sq), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - sq),
        (A + 1) - (A - 1) * c + sq, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - sq);
  }
  float run(float x) {
    float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1; x1 = x; y2 = y1; y1 = y;
    return y;
  }
};

struct JarvisFx {
  static const size_t RING = 8192;  // 2'nin kuvveti; 24 kHz'de 340 ms
  static const size_t MASK = RING - 1;
  float *xh = nullptr, *yh = nullptr;  // giris (EQ sonrasi) ve yansima oncesi gecmis (halka)
  float amount = 0, dbl = 0, comb = 0, er = 0, env = 0, rel = 0;
  Biquad hp, pres, air, lp;
  size_t pos = 0, d1 = 0, d2 = 0, dE[5] = {0};
  float ph1 = 0, ph2 = 0, inc1 = 0, inc2 = 0;  // ikizleme LFO fazlari
  int sr = 24000;

  bool alloc(void *(*allocFn)(size_t)) {
    if (!xh) xh = (float *)allocFn(RING * sizeof(float));
    if (!yh) yh = (float *)allocFn(RING * sizeof(float));
    return xh && yh;
  }

  // amt: 0..1 (JARVIS_FX/100). hpHz: hoparlor korumasi icin bas kesme (ses yukseldikce artar).
  void begin(int rate, float amt, float hpHz = 150) {
    sr = rate; amount = amt; pos = 0;
    // amt 0.6'da film ayari: ikizleme 0.30, metalik 0.50, yansima 0.60
    dbl = 0.5f * amt; comb = 0.83f * amt; er = amt;
    hp.highpass(hpHz > 170 ? hpHz : 170, rate);
    pres.peak(2800, rate, 1.0f, 4.0f);   // anlasilirlik / "telsiz" varligi
    air.highshelf(6000, rate, 3.0f);     // dijital parlaklik
    lp.lowpass(rate > 20000 ? 9500 : rate * 0.4f, rate);
    env = 0.3f;                          // baslangic tepe tahmini (ilk heceler asiri yukselmesin)
    rel = expf(-1.0f / rate);            // ~1 sn'de geri birakma
    if (xh) memset(xh, 0, RING * sizeof(float));
    if (yh) memset(yh, 0, RING * sizeof(float));
    d1 = (size_t)(rate * 0.0043f); d2 = (size_t)(rate * 0.0061f);
    static const float ms[5] = {17, 29, 41, 59, 83};
    for (int k = 0; k < 5; k++) dE[k] = (size_t)(rate * ms[k] / 1000.0f);
    ph1 = 0; ph2 = 1.3f;
    inc1 = 2 * (float)M_PI * 0.31f / rate;
    inc2 = 2 * (float)M_PI * 0.23f / rate;
  }

  size_t tailSamples() const { return (size_t)sr * 12 / 100; }  // 120 ms yanki kuyrugu

  // Kesirli gecikmeli okuma (ms)
  inline float tap(float ms) const {
    float dd = ms * sr / 1000.0f;
    size_t i = (size_t)dd;
    float fr = dd - i;
    return xh[(pos - i) & MASK] * (1 - fr) + xh[(pos - i - 1) & MASK] * fr;
  }

  int16_t process(int16_t in) {
    if (amount <= 0 || !xh || !yh) return in;
    float x = in / 32768.0f;
    x = air.run(pres.run(hp.run(x)));
    xh[pos & MASK] = x;
    // 1) ikizleme: 9 ve 13 ms civarinda yavasca kayan iki kopya -> sentetik parlaklik
    float d = 0.5f * (tap(9 + 1.2f * sinf(ph1)) + tap(13 + 1.5f * sinf(ph2)));
    ph1 += inc1; if (ph1 > 2 * (float)M_PI) ph1 -= 2 * (float)M_PI;
    ph2 += inc2; if (ph2 > 2 * (float)M_PI) ph2 -= 2 * (float)M_PI;
    float y = x + dbl * d;
    // 2) metalik renk: 4.3 ve 6.1 ms gecikmeli kopyalar
    y += comb * (0.35f * xh[(pos - d1) & MASK] - 0.22f * xh[(pos - d2) & MASK]);
    yh[pos & MASK] = y;
    // 3) kisa oda yansimalari
    static const float g[5] = {0.20f, 0.14f, 0.10f, 0.07f, 0.04f};
    float w = 0;
    for (int k = 0; k < 5; k++) w += g[k] * yh[(pos - dE[k]) & MASK];
    y = lp.run(y + er * w);
    pos++;
    // 4) otomatik kazanc (ani atak, yavas birakma) + yumusak kirpma
    float av = fabsf(y);
    env = av > env ? av : env * rel;
    float e = env < 0.35f ? 0.35f : env;  // sessizlikte en fazla ~3x kazanc (hisirti yukselmesin)
    float v = y / e;
    if (v > 1) v = 1; else if (v < -1) v = -1;
    float s = 1.5f * v - 0.5f * v * v * v;
    return (int16_t)(s * 0.85f * 32767.0f);  // tepe payi: kucuk hoparlorde bozulmasin
  }
};
