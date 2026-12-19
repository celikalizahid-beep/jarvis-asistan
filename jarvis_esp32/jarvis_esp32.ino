/*
 * J.A.R.V.I.S. — tamamen ESP32 uzerinde (PC gerekmez)
 * ---------------------------------------------------
 *  XIAO ESP32S3 Sense + OV5640 + MAX98357A, Wi-Fi uzerinden dogrudan Gemini API.
 *
 *  "Jarvis" de (bip) -> konus -> sus   ya da   BOOT dugmesini basili tut -> konus -> birak
 *    1) Ses kaydi (dahili PDM mikrofon, 16 kHz)  ->  Gemini (anlar, gerekirse Google'da arar)
 *    2) Gorsel soru ise OV5640 ile fotograf ceker ve tekrar sorar
 *    3) Cevap Fish Audio ile JARVIS sesine cevrilir (yedek: ElevenLabs), efekt eklenir, MAX98357A'dan calinir
 *  JARVIS konusurken BOOT'a basarsan susar ve seni dinler.
 *  Seri monitore (115200) yazarak da soru sorabilirsin.  /yardim  ile komutlari gor.
 *
 *  Arduino IDE:  Kart "XIAO_ESP32S3", PSRAM "OPI PSRAM" (ZORUNLU)
 *  Kutuphane  :  ArduinoJson 7.x
 *  Ayarlar    :  config.h  (Wi-Fi, API anahtari, ses)
 */
#include <Arduino.h>
#include <WiFi.h>
#include <NetworkClientSecure.h>
#include <ESP_I2S.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include "esp_camera.h"
#include <time.h>
#include <vector>
#include <algorithm>
#include "mbedtls/platform.h"
#include <string>

#include "config.h"
#include "util.h"
#include "fx.h"
#include "net.h"
#include "logweb.h"  // Seri ciktisi Wi-Fi uzerinden de izlenir
#include "pclink.h"  // bilgisayar baglantisi (jarvis_pc uygulamasi)
#if WAKE_WORD
#include "esp_afe_sr_models.h"  // ESP-SR: ses on isleme + WakeNet
#include "esp_afe_config.h"
#include "esp_wn_iface.h"
#include "model_path.h"
#endif

SET_LOOP_TASK_STACK_SIZE(16 * 1024);  // TLS el sikismasi + JSON icin genis yigin

// ------------------------------------------------------------------ Pinler
#define PIN_I2S_BCLK 2   // D1 -> MAX98357A BCLK
#define PIN_I2S_LRC 3    // D2 -> MAX98357A LRC
#define PIN_I2S_DIN 4    // D3 -> MAX98357A DIN
#define PIN_PDM_CLK 42   // dahili mikrofon
#define PIN_PDM_DATA 41
#define PIN_BUTTON 0     // BOOT dugmesi (aktif LOW)
#define PIN_LED 21       // kullanici LED'i (aktif LOW)

// XIAO ESP32S3 Sense kamera konnektoru
#define CAM_PIN_XCLK 10
#define CAM_PIN_SIOD 40
#define CAM_PIN_SIOC 39
#define CAM_PIN_D7 48
#define CAM_PIN_D6 11
#define CAM_PIN_D5 12
#define CAM_PIN_D4 14
#define CAM_PIN_D3 16
#define CAM_PIN_D2 18
#define CAM_PIN_D1 17
#define CAM_PIN_D0 15
#define CAM_PIN_VSYNC 38
#define CAM_PIN_HREF 47
#define CAM_PIN_PCLK 13

#define MIC_RATE 16000
#define API_HOST "generativelanguage.googleapis.com"

// ------------------------------------------------------------------ Durum
I2SClass i2sMic;  // once baslatilir -> I2S0 (PDM RX yalnizca I2S0'da)
I2SClass i2sSpk;
Preferences prefs;

uint32_t spkRate = 24000;   // Fish/ElevenLabs 24 kHz PCM uretir
int volumePct = DEFAULT_VOLUME;
bool cameraOk = false;
bool useThinking = strlen(GEMINI_THINKING) > 0;
bool useSearch = USE_GOOGLE_SEARCH;

uint8_t *recRaw = nullptr;   // 44 bayt WAV basligi + PCM
int16_t *recPcm = nullptr;
const size_t REC_MAX = (size_t)MAX_RECORD_SEC * MIC_RATE;

struct Turn { std::string user, model; };
std::vector<Turn> history;

static void led(bool on) { digitalWrite(PIN_LED, on ? LOW : HIGH); }
static bool buttonDown() { return digitalRead(PIN_BUTTON) == LOW; }

// ================================================================== SES CIKISI
static void spkSetRate(uint32_t r) {
  if (r == spkRate) return;
  i2sSpk.configureTX(r, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
  spkRate = r;
}

static void writeSilence(uint32_t ms) {
  static int16_t z[256 * 2] = {0};
  uint32_t frames = spkRate * ms / 1000;
  while (frames) {
    uint32_t n = frames > 256 ? 256 : frames;
    i2sSpk.write((uint8_t *)z, n * 4);
    frames -= n;
  }
}

// Calar; interruptible ise BOOT'a basilinca durur ve true dondurur.
static bool playPcm(const int16_t *pcm, size_t n, uint32_t sr, bool interruptible) {
  static int16_t st[512 * 2];
  spkSetRate(sr);
  const int vol = volumePct;
  for (size_t i = 0; i < n; i += 512) {
    if (interruptible && buttonDown()) { writeSilence(40); return true; }
    size_t m = (n - i) > 512 ? 512 : (n - i);
    for (size_t k = 0; k < m; k++) {
      int16_t s = (int32_t)pcm[i + k] * vol / 100;
      st[2 * k] = s; st[2 * k + 1] = s;
    }
    i2sSpk.write((uint8_t *)st, m * 4);
  }
  writeSilence(60);
  return false;
}

static void beep(int freq, int ms, int level = 9000) {
  size_t n = spkRate * ms / 1000;
  static int16_t buf[24000 / 2];  // en fazla 500 ms
  if (n > sizeof(buf) / 2) n = sizeof(buf) / 2;
  size_t fade = spkRate / 200;  // 5 ms
  for (size_t i = 0; i < n; i++) {
    float env = 1.0f;
    if (i < fade) env = (float)i / fade;
    else if (n - i < fade) env = (float)(n - i) / fade;
    buf[i] = (int16_t)(level * env * sinf(2 * M_PI * freq * i / spkRate));
  }
  playPcm(buf, n, spkRate, false);
}

static void errorBeep() { beep(440, 120); beep(330, 200); }

#include "blesetup.h"  // Bluetooth ile Wi-Fi kurulumu (telefon uygulamasi)

// ================================================================== MIKROFON
static size_t recordWhileHeld() {
  static int16_t frame[512];
  // eski DMA verisini at
  for (int i = 0; i < 3; i++) i2sMic.readBytes((char *)frame, sizeof frame);
  float pin = 0, pout = 0;
  size_t n = 0;
  uint32_t releasedAt = 0;
  led(true);
  while (n < REC_MAX) {
    if (!buttonDown()) {
      if (!releasedAt) releasedAt = millis();
      else if (millis() - releasedAt > 80) break;  // kontak sicramasina karsi
    } else releasedAt = 0;
    size_t got = i2sMic.readBytes((char *)frame, sizeof frame) / 2;
    for (size_t i = 0; i < got && n < REC_MAX; i++) {
      float x = frame[i];
      float y = x - pin + 0.995f * pout;  // DC sapmasini at
      pin = x; pout = y;
      int32_t v = (int32_t)(y * MIC_GAIN);
      recPcm[n++] = v > 32767 ? 32767 : (v < -32768 ? -32768 : v);
    }
  }
  led(false);
  return n;
}

// Kaydin basindaki ve sonundaki sessizligi atar: Gemini sesi saniye basi (~25 token) ucretlendirir.
// Yeni ornek sayisini dondurur; konusma bulamazsa kayda dokunmaz.
static size_t trimSilence(size_t n) {
  const size_t F = MIC_RATE / 50;  // 20 ms'lik dilimler
  const size_t frames = n / F;
  if (frames < 10) return n;
  std::vector<float> r(frames);
  for (size_t f = 0; f < frames; f++) {
    double e = 0;
    for (size_t i = 0; i < F; i++) { float v = recPcm[f * F + i]; e += v * v; }
    r[f] = sqrtf(e / F);
  }
  std::vector<float> srt = r;
  std::nth_element(srt.begin(), srt.begin() + frames / 5, srt.end());
  float noise = srt[frames / 5];  // en sessiz %20'lik dilim = ortam gurultusu
  float thr = noise * 3 > WAKE_MIN_RMS ? noise * 3 : WAKE_MIN_RMS;
  long first = -1, last = -1;
  for (size_t f = 0; f < frames; f++)
    if (r[f] > thr) { if (first < 0) first = f; last = f; }
  if (first < 0) return n;
  size_t a = first > 8 ? first - 8 : 0;                        // 160 ms once
  size_t b = (size_t)last + 13 >= frames ? n : (last + 13) * F;  // 240 ms sonra
  a *= F;
  if (a) memmove(recPcm, recPcm + a, (b - a) * 2);
  return b - a;
}

static void writeWavHeader(uint8_t *h, size_t samples, uint32_t sr) {
  uint32_t dataLen = samples * 2;
  auto w32 = [&](int o, uint32_t v) { h[o] = v; h[o + 1] = v >> 8; h[o + 2] = v >> 16; h[o + 3] = v >> 24; };
  auto w16 = [&](int o, uint16_t v) { h[o] = v; h[o + 1] = v >> 8; };
  memcpy(h, "RIFF", 4); w32(4, 36 + dataLen); memcpy(h + 8, "WAVEfmt ", 8);
  w32(16, 16); w16(20, 1); w16(22, 1); w32(24, sr); w32(28, sr * 2); w16(32, 2); w16(34, 16);
  memcpy(h + 36, "data", 4); w32(40, dataLen);
}

// ================================================================== "JARVIS" UYANDIRMA KELIMESI
// Espressif ESP-SR WakeNet ("Jarvis" modeli) cihaz uzerinde, internetsiz calisir.
// Model flash'taki "model" bolumunde durur (bir kez yuklenir; README'ye bakin).
#if WAKE_WORD
// ESP_SR kutuphanesi yerine AFE + WakeNet dogrudan kullanilir: kutuphanenin
// komut (MultiNet) kurulumu bu surumde cokuyor ve komutlara ihtiyacimiz yok.
static volatile bool wakeHeard = false;
static volatile bool srPaused = false, srFeedIdle = true;
static volatile uint32_t srResumeAt = 0;
static bool srOn = false;
static volatile float srNoise = 400;  // ortam gurultusu (RMS) tahmini; konusma sonu tespiti icin
static volatile uint32_t srFeeds = 0, srFetches = 0, srFetchFail = 0;  // tani sayaclari (/mic)
static volatile float srPeakRms = 0, srMaxVol = -200;
static volatile bool srDebug = false;
static volatile float srGain = WAKE_GAIN;  // /kazanc ile degisir
static float srPin = 0, srPout = 0;
static const esp_afe_sr_iface_t *afe = nullptr;
static esp_afe_sr_data_t *afeData = nullptr;

// Mikrofondan okur: DC sapmasi atilir, kazanc uygulanir (ham PDM cok sessiz), gurultu tabani izlenir.
static size_t srReadMic(int16_t *s, size_t samples) {
  size_t n = i2sMic.readBytes((char *)s, samples * 2) / 2;
  double e = 0;
  for (size_t i = 0; i < n; i++) {
    float x = s[i];
    float y = x - srPin + 0.995f * srPout;
    srPin = x; srPout = y;
    int32_t v = (int32_t)(y * srGain);
    v = v > 32767 ? 32767 : (v < -32768 ? -32768 : v);
    s[i] = v;
    e += (double)v * v;
  }
  if (n) {  // gurultu tabani: hizli asagi, cok yavas yukari
    float rms = sqrtf(e / n);
    float nf = srNoise;
    srNoise = rms < nf ? nf * 0.9f + rms * 0.1f : nf * 0.998f + rms * 0.002f;
    if (rms > srPeakRms) srPeakRms = rms;
  }
  return n;
}

static void srFeedTask(void *) {
  const int chunk = afe->get_feed_chunksize(afeData);
  const int ch = afe->get_feed_channel_num(afeData);
  Log.printf("[UYANDIRMA] parca %d ornek, %d kanal, %d Hz\n", chunk, ch, afe->get_samp_rate(afeData));
  int16_t *buf = (int16_t *)heap_caps_malloc(chunk * ch * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!buf) { Log.println("!! [UYANDIRMA] tampon yok"); vTaskDelete(nullptr); }
  for (;;) {
    if (srPaused) { srFeedIdle = true; vTaskDelay(10); continue; }
    srFeedIdle = false;
    size_t n = srReadMic(buf, chunk);
    if (srPaused || n != (size_t)chunk) continue;  // durdurulurken okunan veri atilir
    for (int i = chunk - 1; ch > 1 && i >= 0; i--)  // tek mikrofon -> kanal sayisina yay
      for (int f = ch - 1; f >= 0; f--) buf[i * ch + f] = f == 0 ? buf[i] : 0;
    afe->feed(afeData, buf);
    srFeeds = srFeeds + 1;
  }
}

static void srDetectTask(void *) {
  for (;;) {
    afe_fetch_result_t *r = afe->fetch_with_delay(afeData, pdMS_TO_TICKS(100));
    if (!r || r->ret_value == ESP_FAIL) { srFetchFail = srFetchFail + 1; vTaskDelay(5); continue; }
    srFetches = srFetches + 1;
    if (r->data_volume > srMaxVol) srMaxVol = r->data_volume;
    if (r->wakeup_state != WAKENET_NO_DETECT && srDebug)
      Log.printf("[UYANDIRMA] wakenet durumu %d (kelime %d)\n", (int)r->wakeup_state, r->wake_word_index);
    if (r->wakeup_state == WAKENET_DETECTED && !srPaused && millis() - srResumeAt > 1500) wakeHeard = true;
  }
}

// /mic: 10 sn boyunca mikrofon seviyesi ve WakeNet sayaclarini yazar (tani icin)
static void srDiag(int secs) {
  if (!srOn) { Log.println("Uyandirma calismiyor."); return; }
  Log.printf("%d sn boyunca olculuyor (kazanc %.0f); simdi birkac kez \"Jarvis\" deyin...\n", secs, (float)srGain);
  beep(1000, 120); beep(1000, 120);  // olcum basladi
  srDebug = true;
  for (int s = 0; s < secs; s++) {
    uint32_t f0 = srFeeds, g0 = srFetches, x0 = srFetchFail;
    srPeakRms = 0; srMaxVol = -200;
    delay(1000);
    Log.printf("  besleme %lu/sn, sonuc %lu/sn, hata %lu | mikrofon tepe RMS %.0f, gurultu %.0f, AFE hacim %.1f dBFS%s\n",
                  srFeeds - f0, srFetches - g0, srFetchFail - x0, srPeakRms, srNoise, srMaxVol,
                  wakeHeard ? "  <-- UYANDI" : "");
  }
  srDebug = false;
  wakeHeard = false;
}

static void wakeBegin() {
  Log.printf("[UYANDIRMA] baslatiliyor... Heap bos: %u KB\n", ESP.getFreeHeap() / 1024);
  uint32_t t0 = millis();
  srmodel_list_t *models = esp_srmodel_init("model");
  if (!models || models->num == 0) {
    Log.println("!! [UYANDIRMA] flash'ta ses modeli yok (srmodels_jarvis.bin yuklenmeli, README)");
    return;
  }
  afe_config_t *cfg = afe_config_init("M", models, AFE_TYPE_SR, AFE_MODE_LOW_COST);
  if (!cfg || !cfg->wakenet_model_name) {
    Log.println("!! [UYANDIRMA] uyandirma modeli bulunamadi");
    if (cfg) afe_config_free(cfg);
    return;
  }
  cfg->aec_init = false;   // hoparlor referansi yok
  cfg->vad_init = false;   // konusma sonunu kendimiz buluyoruz
  cfg->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;  // dahili RAM TLS icin kalsin
  cfg->afe_perferred_core = 0;
  Log.printf("[UYANDIRMA] model: %s\n", cfg->wakenet_model_name);
  afe = esp_afe_handle_from_config(cfg);
  afeData = afe ? afe->create_from_config(cfg) : nullptr;
  afe_config_free(cfg);
  if (!afeData) { Log.println("!! [UYANDIRMA] AFE olusturulamadi"); return; }
  srResumeAt = millis();
  xTaskCreatePinnedToCore(srFeedTask, "srfeed", 4096, nullptr, 5, nullptr, 0);
  xTaskCreatePinnedToCore(srDetectTask, "srdetect", 8192, nullptr, 4, nullptr, 1);
  srOn = true;
  srGain = prefs.getFloat("wgain", WAKE_GAIN);
  float thr = prefs.getFloat("wthr", 0);
  if (thr >= 0.3f && thr <= 0.95f) afe->set_wakenet_threshold(afeData, 1, thr);
  Log.printf("[UYANDIRMA] kazanc %.0f, esik %s\n", (float)srGain, thr > 0 ? String(thr, 2).c_str() : "varsayilan");
  Log.printf("[UYANDIRMA] \"Jarvis\" dinleniyor (%lu ms) | Heap bos: %u KB\n", millis() - t0, ESP.getFreeHeap() / 1024);
}

static void wakePause() {
  if (!srOn) return;
  srPaused = true;
  for (int i = 0; i < 20 && !srFeedIdle; i++) delay(5);  // elindeki mikrofon okumasini bitirsin
}

static void wakeResume() {
  if (!srOn) return;
  wakeHeard = false;
  srResumeAt = millis();
  srPaused = false;
}
#else
static volatile bool wakeHeard = false;
static void wakeBegin() {}
static void wakePause() {}
static void wakeResume() {}
static void srDiag(int) { Log.println("Uyandirma kapali (WAKE_WORD 0)."); }
#endif

// "Jarvis"ten sonra: konusma bitene kadar (WAKE_SILENCE_MS sessizlik) kaydeder.
// Hic konusulmazsa 0 dondurur.
static size_t recordUntilSilence() {
  static int16_t frame[512];
  for (int i = 0; i < 2; i++) i2sMic.readBytes((char *)frame, sizeof frame);  // bip yankisini at
#if WAKE_WORD
  float noise = srNoise * MIC_GAIN / srGain;  // uyandirma yolunun kazancindan kayit kazancina
#else
  float noise = 400;
#endif
  const float thr = noise * 2.5f > WAKE_MIN_RMS ? noise * 2.5f : WAKE_MIN_RMS;
  float pin = 0, pout = 0, peak = 0;
  size_t n = 0;
  uint32_t elapsed = 0, silentMs = 0, speechMs = 0;
  led(true);
  while (n < REC_MAX) {
    if (buttonDown()) break;  // dugmeyle de bitirilebilir
    size_t got = i2sMic.readBytes((char *)frame, sizeof frame) / 2;
    if (!got) break;
    double e = 0;
    for (size_t i = 0; i < got && n < REC_MAX; i++) {
      float x = frame[i];
      float y = x - pin + 0.995f * pout;
      pin = x; pout = y;
      int32_t v = (int32_t)(y * MIC_GAIN);
      v = v > 32767 ? 32767 : (v < -32768 ? -32768 : v);
      recPcm[n++] = v;
      e += (double)v * v;
    }
    float rms = sqrtf(e / got);
    if (rms > peak) peak = rms;
    uint32_t ms = got * 1000 / MIC_RATE;
    elapsed += ms;
    if (rms > thr) { speechMs += ms; silentMs = 0; }
    else silentMs += ms;
    if (speechMs >= 150 && silentMs >= WAKE_SILENCE_MS) break;  // konustu ve sustu
    if (speechMs < 150 && elapsed >= WAKE_LISTEN_MS) { n = 0; break; }  // kimse konusmadi
  }
  led(false);
  Log.printf("[VAD] gurultu %.0f, esik %.0f, tepe %.0f, konusma %lu ms\n", noise, thr, peak, speechMs);
  size_t sil = (size_t)silentMs * MIC_RATE / 1000, keep = MIC_RATE / 5;  // sondaki sessizligi kirp (200 ms birak)
  if (n && sil > keep && n > sil) n -= sil - keep;
  return n;
}

// ================================================================== KAMERA
static bool setupCamera() {
  camera_config_t c = {};
  c.ledc_channel = LEDC_CHANNEL_0; c.ledc_timer = LEDC_TIMER_0;
  c.pin_d0 = CAM_PIN_D0; c.pin_d1 = CAM_PIN_D1; c.pin_d2 = CAM_PIN_D2; c.pin_d3 = CAM_PIN_D3;
  c.pin_d4 = CAM_PIN_D4; c.pin_d5 = CAM_PIN_D5; c.pin_d6 = CAM_PIN_D6; c.pin_d7 = CAM_PIN_D7;
  c.pin_xclk = CAM_PIN_XCLK; c.pin_pclk = CAM_PIN_PCLK; c.pin_vsync = CAM_PIN_VSYNC; c.pin_href = CAM_PIN_HREF;
  c.pin_sccb_sda = CAM_PIN_SIOD; c.pin_sccb_scl = CAM_PIN_SIOC; c.pin_pwdn = -1; c.pin_reset = -1;
  c.xclk_freq_hz = 20000000;
  c.pixel_format = PIXFORMAT_JPEG;
  c.frame_size = CAMERA_FRAMESIZE;
  c.jpeg_quality = 12;
  c.fb_count = 2;
  c.fb_location = CAMERA_FB_IN_PSRAM;
  c.grab_mode = CAMERA_GRAB_LATEST;
  // Sensor bazen ilk denemede cevap vermiyor (kablo/isinma): birkac kez denenir.
  esp_err_t err = ESP_FAIL;
  for (int i = 0; i < 3 && err != ESP_OK; i++) {
    if (i) { esp_camera_deinit(); delay(400); Log.printf("[KAMERA] yeniden deneniyor (%d/3)...\n", i + 1); }
    err = esp_camera_init(&c);
  }
  if (err != ESP_OK) {
    Log.printf("[KAMERA] baslatilamadi (0x%x)! Kamera kablosunu yerine oturtun, karti USB'den cikarip takin.\n", err);
    return false;
  }
  sensor_t *s = esp_camera_sensor_get();
  Log.printf("[KAMERA] PID 0x%x %s\n", s->id.PID, s->id.PID == OV5640_PID ? "(OV5640)" : "");
  // Goruntu ters ise:  s->set_vflip(s, 1);  s->set_hmirror(s, 1);
  return true;
}

// Bundan kucuk JPEG siyah/karanlik kare sayilir (VGA normal kare ~15-40 KB, siyah kare ~3-5 KB).
#ifndef CAM_MIN_JPEG
#define CAM_MIN_JPEG 6000
#endif

// Otomatik pozlama/kazanc/beyaz dengesi: guc dususunde sensor sifirlanirsa kapali kalabiliyor.
static void camAuto() {
  sensor_t *s = esp_camera_sensor_get();
  if (!s) return;
  s->set_exposure_ctrl(s, 1);
  s->set_gain_ctrl(s, 1);
  s->set_whitebal(s, 1);
}

// skip kare atilir (pozlama otursun), sonraki kare dondurulur.
static camera_fb_t *grabFresh(int skip) {
  for (int i = 0; i < skip; i++) {
    camera_fb_t *fb = esp_camera_fb_get();
    if (fb) esp_camera_fb_return(fb);
  }
  return esp_camera_fb_get();
}

static bool darkFrame(camera_fb_t *fb) { return fb && fb->len < CAM_MIN_JPEG; }

// Siyah kare gelirse once biraz beklenir, olmazsa kamera yeniden baslatilir.
// Kamera uzun sure acik kalinca bazen kare vermeyi birakiyor: o zaman da yeniden baslatilir.
static camera_fb_t *takePhoto() {
  camera_fb_t *fb = nullptr;
  if (cameraOk) {
    camAuto();
    fb = grabFresh(3);
    if (fb && !darkFrame(fb)) return fb;
    if (fb) {
      Log.printf("[KAMERA] siyah kare (%u bayt), pozlama bekleniyor...\n", fb->len);
      esp_camera_fb_return(fb);
      delay(600);
      fb = grabFresh(4);
      if (fb && !darkFrame(fb)) { Log.println("[KAMERA] beklemek ise yaradi"); return fb; }
      if (fb) esp_camera_fb_return(fb);
      Log.println("[KAMERA] hala siyah, kamera yeniden baslatiliyor...");
    } else {
      Log.println("[KAMERA] kare gelmedi, kamera yeniden baslatiliyor...");
    }
    esp_camera_deinit();
  }
  delay(100);
  cameraOk = setupCamera();
  if (!cameraOk) return nullptr;
  camAuto();
  delay(1000);  // OV5640 otomatik pozlamasi ~1 sn'de oturur
  fb = grabFresh(6);
  if (!fb) Log.println("[KAMERA] yeniden baslatma da kare vermedi");
  else if (darkFrame(fb))
    Log.printf("[KAMERA] yeniden baslatma sonrasi da siyah (%u bayt): lens/kablo/isik kontrol edin\n", fb->len);
  else Log.println("[KAMERA] yeniden baslatma ise yaradi");
  return fb;
}

// ================================================================== HTTPS
// ---- Kalici TLS baglantisi: her istekte ~1 sn'lik el sikisma tekrarlanmaz.
static NetworkClientSecure api;
static uint32_t apiLastUse = 0;
static volatile bool apiConnecting = false;
#define API_IDLE_MS 50000  // bu kadar bos kalan baglanti yenilenir (sunucu kapatmis olabilir)

static bool apiFresh() { return api.connected() && millis() - apiLastUse < API_IDLE_MS; }

// ---- Yedek servisler: Gemini'nin kotasi dolunca sirayla bunlara gecilir (config.h).
// Hepsi ayni ikinci TLS baglantisini kullanir (ayni anda tek sunucu; bellek icin).
enum Svc {
  S_GEMINI,                              // Gemini sohbet
  S_GROQ, S_CF, S_OR,                    // yedek sohbet + goruntu
  S_GROQ_STT, S_CF_STT,                  // sesi yaziya dokme (yedek sohbet sesi dinleyemez)
  S_CARTESIA, S_ELEVEN, S_FISH,          // ses: hizlidan yavasa
  S_GROQ_WEB,                            // internet aramasi (Groq Compound)
  S_COUNT
};
static const char *const SVC_NAME[S_COUNT] = {
  "Gemini", "Groq", "Cloudflare", "OpenRouter",
  "Groq Whisper", "Cloudflare Whisper", "Cartesia", "ElevenLabs", "Fish Audio", "Groq arama",
};
static uint32_t pauseUntil[S_COUNT] = {0};
#define PAUSE_MS (15UL * 60 * 1000)          // kota dolunca o servis 15 dk atlanir
#define BADKEY_PAUSE_MS (6UL * 3600 * 1000)  // anahtar/yetki hatasinda 6 saat
static bool pausedNow(uint32_t until) { return until && (int32_t)(until - millis()) > 0; }
static bool svcPaused(int s) { return pausedNow(pauseUntil[s]); }


// HTTP hatasina gore servisi bir sure atla. Atlandiysa true.
static bool notePause(int s, int code) {
  uint32_t ms = 0;
  if (code == 429 || code == 402) ms = PAUSE_MS;                 // kota / kredi bitti
  else if (code == 401 || code == 403) ms = BADKEY_PAUSE_MS;     // anahtar yanlis / yetki yok
  if (!ms) return false;
  pauseUntil[s] = millis() + ms;
  Log.printf("[YEDEK] %s: %s -> %lu dk atlanacak\n", SVC_NAME[s],
                code == 429 || code == 402 ? "kota/limit doldu" : "anahtar ya da yetki hatasi", ms / 60000);
  return true;
}

static NetworkClientSecure alt;
static char altHost[80] = "";
static uint32_t altLastUse = 0;
static const char *altPreHost = nullptr;  // Gemini molada iken onceden baglanilacak yedek sunucu

static bool altFresh(const char *host) {
  return alt.connected() && strcmp(altHost, host) == 0 && millis() - altLastUse < API_IDLE_MS;
}

static bool altConnect(const char *host) {
  api.stop();  // bellek: iki TLS baglantisi ayni anda acik kalmasin
  alt.stop();
  alt.useBuiltinCACertBundle();
  alt.setHandshakeTimeout(20);
  uint32_t t0 = millis();
  bool ok = alt.connect(host, 443);
  altLastUse = millis();
  strlcpy(altHost, ok ? host : "", sizeof altHost);
  Log.printf("[YEDEK] %s TLS %s (%lu ms)\n", host, ok ? "kuruldu" : "BASARISIZ", millis() - t0);
  return ok;
}

static bool apiConnect() {
  alt.stop();
  altHost[0] = 0;
  api.stop();
  api.useBuiltinCACertBundle();  // sertifika dogrulamasi acik
  api.setHandshakeTimeout(20);
  uint32_t t0 = millis();
  bool ok = api.connect(API_HOST, 443);
  apiLastUse = millis();
  Log.printf("[TLS] baglanti %s (%lu ms)\n", ok ? "kuruldu" : "BASARISIZ", millis() - t0);
  return ok;
}

static void ttsPreconnect();  // ses sunucusu (Fish) baglantisi: asagida

static void preconnectTask(void *) {
  if (svcPaused(S_GEMINI) && altPreHost) { if (!altFresh(altPreHost)) altConnect(altPreHost); }
  else if (!apiFresh()) apiConnect();
  apiConnecting = false;  // sohbet istegi beklemesin
  ttsPreconnect();        // cevap gelene kadar ses sunucusuna da baglan (ayri baglanti, tampon PSRAM'de)
  vTaskDelete(nullptr);
}

// Kullanici konusurken baglantiyi arka planda hazirlar (kayit bitince beklemeden istek atilir).
static void apiPreconnect() {
  if (apiConnecting || WiFi.status() != WL_CONNECTED) return;
  apiConnecting = true;
  if (xTaskCreatePinnedToCore(preconnectTask, "tls", 12288, nullptr, 1, nullptr, 0) != pdPASS)
    apiConnecting = false;
}

// Govde okunduktan sonra: baglanti temizse acik tutulur, degilse kapatilir.
static void apiEnd(Body &b) {
  if (b.err || b.closeAfter || !b.done) api.stop();
  else apiLastUse = millis();
}

// Durum satiri + basliklari okur; HTTP kodunu dondurur (<0 = gecersiz cevap).
static int readHttpHead(NetworkClientSecure &c, Body &rb, uint32_t waitMs) {
  uint32_t t0 = millis();  // model dusunurken bir sure bekler
  while (!c.available() && c.connected() && millis() - t0 < waitMs) delay(5);
  String status = readLine(c, 5000);
  if (!status.startsWith("HTTP/") || status.length() < 12) return -3;
  rb = Body();
  rb.c = &c;
  int code = status.substring(9, 12).toInt();
  for (;;) {
    String h = readLine(c, 5000);
    if (h.length() == 0) break;
    h.toLowerCase();
    if (h.startsWith("transfer-encoding:") && h.indexOf("chunked") > 0) rb.chunked = true;
    else if (h.startsWith("content-length:")) rb.left = h.substring(15).toInt();
    else if (h.startsWith("connection:") && h.indexOf("close") > 0) rb.closeAfter = true;
  }
  if (rb.chunked) rb.left = -1;
  else if (rb.left < 0) rb.closeAfter = true;
  return code;
}

// Govdeyi parca parca gonderir.
static bool sendBody(NetworkClientSecure &c, const char *hdr, PBuf &body) {
  bool ok = c.print(hdr) == strlen(hdr);
  size_t sent = 0;
  while (ok && sent < body.len) {
    size_t n = body.len - sent > 8192 ? 8192 : body.len - sent;
    size_t w = c.write(body.p + sent, n);
    if (w == 0) ok = false;
    else sent += w;
  }
  return ok;
}

// Istegi gonderir, durum satiri + basliklari okur. HTTP kodunu dondurur (<0 = ag hatasi).
static int apiRequest(const char *model, const char *method, PBuf &body, Body &rb) {
  if (WiFi.status() != WL_CONNECTED) return -10;
  while (apiConnecting) delay(5);  // arka plandaki baglanti bitsin
  for (int attempt = 0; attempt < 2; attempt++) {
    bool reused = apiFresh();
    if (!reused && !apiConnect()) return -1;
    char hdr[600];
    snprintf(hdr, sizeof hdr,
             "POST /v1beta/models/%s:%s HTTP/1.1\r\nHost: " API_HOST "\r\n"
             "x-goog-api-key: " GEMINI_API_KEY "\r\nContent-Type: application/json\r\n"
             "Content-Length: %u\r\n\r\n",
             model, method, (unsigned)body.len);
    bool ok = sendBody(api, hdr, body);
    if (ok) {
      int code = readHttpHead(api, rb, 90000);
      if (code > 0) return code;
    }
    api.stop();
    if (!reused) return ok ? -3 : -2;
    Log.println("[TLS] eski baglanti kopmus, yeniden baglaniliyor...");
  }
  return -3;
}

// Gemini'ye POST; cevap govdesi resp'e yazilir. HTTP durum kodunu dondurur (<0 = ag hatasi).
static int geminiPost(const char *model, const char *method, PBuf &body, PBuf &resp) {
  resp.clear();
  Body rb;
  int code = apiRequest(model, method, body, rb);
  if (code < 0) return code;
  static uint8_t tmp[2048];
  int r;
  while ((r = rb.read(tmp, sizeof tmp, 30000)) > 0) resp.add(tmp, r);
  apiEnd(rb);
  if (resp.oom) Log.println("!! Bellek yetmedi (cevap cok buyuk)");
  return code;
}

static void printApiError(int code, PBuf &resp) {
  Log.printf("[GEMINI] HTTP %d\n", code);
  if (resp.len) Log.printf("%.*s\n", (int)(resp.len > 600 ? 600 : resp.len), resp.c_str());
}

// ================================================================== GEMINI SOHBET
static std::string nowText() {
  struct tm t;
  if (!getLocalTime(&t, 50)) return "bilinmiyor";
  static const char *gun[] = {"Pazar", "Pazartesi", "Salı", "Çarşamba", "Perşembe", "Cuma", "Cumartesi"};
  char b[64];
  strftime(b, sizeof b, "%d.%m.%Y %H:%M", &t);
  return std::string(b) + " " + gun[t.tm_wday];
}

// Her istekte tekrar gonderildigi icin kisa tutuldu (~200 token; eskisi ~430).
static std::string systemPrompt() {
  std::string s =
      "Sen JARVIS'sin: masadaki cihazda yaşayan, mikrofonu, kamerası ve hoparlörü olan kişisel asistan. "
      "Sakin, zeki, kibar; kuru İngiliz uşağı esprisi. Kullanıcıya \"" USER_TITLE "\" de. Saat: " + nowText() + ".\n"
      "Biçim: <duydum>kullanıcının sözü</duydum><eylem>yok</eylem><cevap>sesli okunacak cevap</cevap>\n"
      "Eylem: yok | foto (görmen gerekirse; cevap boş kalsın)" +
      std::string(strlen(GROQ_API_KEY) > 10 ? " | ara:arama sorgusu (internetten güncel bilgi gerekirse: fiyat, haber, "
                                              "hava, kur, skor, tarih; cevap boş kalsın)" : "") +
      " | ses:0-100 (şu an " + std::to_string(volumePct) + ")" +
      std::string(pcConnected
          ? " | pc:işlem değer (kullanıcının Windows bilgisayarına tam erişimin var; işlemler: ac <uygulama/site/klasör>, "
            "kapat <uygulama>, web <adres ya da arama>, muzik <şarkı, sanatçı ya da tarif: YouTube'da arayıp çalar; 'en çok dinlenen şarkı', 'sakin piyano' gibi tarifleri de doğrudan yaz, önce arama yapma>, "
            "ses <0-100|artir|azalt|sessiz>, medya <oynat|sonraki|onceki>, yaz <metin>, tus <ör. ctrl+c alt+f4 enter>, "
            "ekran, kilitle, masaustu, bilgi, guc <kapat|yeniden|uyku|iptal>, komut <PowerShell; listede olmayan "
            "her iş için>. Uygulama adını orijinal yazımıyla yaz (sesten 'klod' gelirse Claude, 'krom' Chrome). "
            "Birden çok adım ' && ' ile: pc:ac Hesap Makinesi && yaz 3*4= ; cevap kısa onay, bilgi/komut için boş)"
          : "") + ".\n"
      "Kısa cevap ver (1-2 cümle, istenirse uzun). Markdown/emoji yok. Kullanıcının dilinde konuş. "
      "Anlaşılmazsa tekrar iste. Uydurma.";
  if (useSearch) s += " Güncel bilgi için Google aramasını kullan.";
  return s;
}

// Sohbet modelleri: biri kota (429) / yogunluk (503) hatasi verirse siradakine gecilir.
static const char *const CHAT_MODELS[] = {
  GEMINI_MODEL, "gemini-3.1-flash-lite", "gemini-3-flash-preview", "gemini-flash-lite-latest",
};
static const int CHAT_MODEL_COUNT = sizeof(CHAT_MODELS) / sizeof(CHAT_MODELS[0]);
static int chatModelIdx = 0;

// Tek tur: istege bagli ses (wav), fotograf (jpg) ve metin gonderir; ham cevap metnini dondurur.
static bool geminiQuotaOut = false;  // son hata: tum modellerin kotasi dolu
static bool askGemini(const uint8_t *wav, size_t wavLen, const uint8_t *jpg, size_t jpgLen,
                      const std::string &text, bool withHistory, std::string &out) {
  int switched = 0;
  geminiQuotaOut = false;
  for (int attempt = 0; attempt < 2 + CHAT_MODEL_COUNT; attempt++) {
    PBuf body;
    body.reserve(4096 + (wavLen + jpgLen) * 4 / 3);
    body.add("{\"systemInstruction\":{\"parts\":[{\"text\":\"");
    body.addEsc(systemPrompt());
    body.add("\"}]},\"contents\":[");
    if (withHistory) for (auto &t : history) {
      body.add("{\"role\":\"user\",\"parts\":[{\"text\":\""); body.addEsc(t.user);
      body.add("\"}]},{\"role\":\"model\",\"parts\":[{\"text\":\""); body.addEsc(t.model);
      body.add("\"}]},");
    }
    body.add("{\"role\":\"user\",\"parts\":[");
    bool first = true;
    if (wav) {
      body.add("{\"inlineData\":{\"mimeType\":\"audio/wav\",\"data\":\"");
      body.addB64(wav, wavLen);
      body.add("\"}}");
      first = false;
    }
    if (jpg) {
      if (!first) body.addc(',');
      body.add("{\"inlineData\":{\"mimeType\":\"image/jpeg\",\"data\":\"");
      body.addB64(jpg, jpgLen);
      body.add("\"}}");
      first = false;
    }
    if (!text.empty()) {
      if (!first) body.addc(',');
      body.add("{\"text\":\""); body.addEsc(text); body.add("\"}");
    }
    body.add("]}]");
    if (useSearch) body.add(",\"tools\":[{\"googleSearch\":{}}]");
    body.add(",\"generationConfig\":{\"maxOutputTokens\":" + std::to_string(MAX_REPLY_TOKENS));
    if (jpg) body.add(",\"mediaResolution\":\"" CAMERA_DETAIL "\"");  // goruntu tokeni: LOW ~280
    if (useThinking) { body.add(",\"thinkingConfig\":{\"thinkingLevel\":\""); body.add(GEMINI_THINKING); body.add("\"}"); }
    body.add("}}");
    if (body.oom) { Log.println("!! Istek icin bellek yok"); return false; }

    PBuf resp;
    uint32_t t0 = millis();
    const char *model = CHAT_MODELS[chatModelIdx];
    int code = geminiPost(model, "generateContent", body, resp);
    body.release();
    Log.printf("[GEMINI] %s -> %d (%lu ms)\n", model, code, millis() - t0);
    if (code == 200) {
      JsonDocument doc;
      if (deserializeJson(doc, (const char *)resp.p, resp.len)) { Log.println("JSON okunamadi"); return false; }
      out.clear();
      for (JsonObject part : doc["candidates"][0]["content"]["parts"].as<JsonArray>()) {
        if (part["thought"] | false) continue;
        const char *t = part["text"];
        if (t) out += t;
      }
      if (out.empty()) {
        const char *why = doc["candidates"][0]["finishReason"] | "?";
        Log.printf("Bos cevap (finishReason=%s)\n", why);
        return false;
      }
      return true;
    }
    printApiError(code, resp);
    // 429 + arama: Google aramasinin kotasi yok -> aramayi kapatip tekrar dene
    if (code == 429 && attempt == 0 && useSearch) {
      Log.println("Google aramasi icin kota yok; arama kapatilip tekrar deneniyor...");
      useSearch = false;
      continue;
    }
    // 400: bazi modeller dusunme ayarini/aramayi desteklemeyebilir -> kapatip bir kez daha dene
    if (code == 400 && attempt == 0 && (useThinking || useSearch)) {
      Log.println("Dusunme ayari ve arama kapatilip tekrar deneniyor...");
      useThinking = false; useSearch = false;
      continue;
    }
    // kota doldu / model yok / sunucu yogun: siradaki modele gec
    if ((code == 429 || code == 404 || code == 503) && switched < CHAT_MODEL_COUNT - 1) {
      switched++;
      chatModelIdx = (chatModelIdx + 1) % CHAT_MODEL_COUNT;
      prefs.putInt("chat", chatModelIdx);  // yeniden baslatinca dolu modeli tekrar denemesin
      Log.printf("[GEMINI] %s deneniyor...\n", CHAT_MODELS[chatModelIdx]);
      continue;
    }
    if (code == 429) {
      geminiQuotaOut = true;
      Log.println(">> Tum Gemini sohbet modellerinin kotasi dolu (HTTP 429).");
    }
    return false;
  }
  return false;
}

// ================================================================== AKIS HALINDE CALMA
// TTS sesi ag'dan parca parca geldikce bu tampona yazilir; ayri bir gorev hoparlore calar.
// Boylece cevabin tamami inmeden (~0.6 sn sonra) konusmaya baslanir.
#define PLAY_MAX_SAMPLES (60 * 24000)  // en fazla ~60 sn konusma
#define PREBUFFER_MS 400               // ag dalgalanmasina karsi baslangic tamponu
#define REBUFFER_MS 250                // veri gecikirse bu kadar birikince devam et
static int16_t *playBuf = nullptr;
static volatile size_t playWr = 0, playRd = 0;
static volatile bool playEos = false, playActive = false, playAbort = false, playInterrupted = false;
static volatile uint32_t playUnderruns = 0;
static TaskHandle_t playTask = nullptr;
static JarvisFx fx;

static void playerTask(void *) {
  static int16_t st[256 * 2];
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    const size_t pre = spkRate * PREBUFFER_MS / 1000;
    while (!playEos && !playAbort && playWr < pre) {
      if (buttonDown()) { playInterrupted = true; break; }
      vTaskDelay(1);
    }
    while (!playAbort && !playInterrupted) {
      if (buttonDown()) { playInterrupted = true; break; }
      size_t avail = playWr - playRd;
      if (avail == 0) {
        if (playEos) break;
        // veri gecikti (zayif Wi-Fi): parca parca sessizlik eklemek cizirti yapar;
        // bunun yerine biraz birikene kadar bir kez bekle (I2S bu sirada sifir calar)
        playUnderruns = playUnderruns + 1;
        const size_t target = playRd + spkRate * REBUFFER_MS / 1000;
        while (!playEos && !playAbort && playWr < target) {
          if (buttonDown()) { playInterrupted = true; break; }
          vTaskDelay(2);
        }
        continue;
      }
      size_t m = avail > 256 ? 256 : avail;
      const int vol = volumePct;
      for (size_t k = 0; k < m; k++) {
        int16_t s = (int32_t)playBuf[playRd + k] * vol / 100;
        st[2 * k] = s; st[2 * k + 1] = s;
      }
      i2sSpk.write((uint8_t *)st, m * 4);
      playRd += m;
    }
    writeSilence(60);
    playActive = false;
  }
}

static void playBegin(uint32_t sr) {
  spkSetRate(sr);
  // ses %30'a kadar 150 Hz, %100'de 350 Hz bas kesme: yuksek seste hoparlor cizirdamasin
  const int v = volumePct;
  const float hp = v <= 30 ? 150.0f : 150.0f + (v - 30) * 200.0f / 70.0f;
  fx.begin(sr, JARVIS_FX / 100.0f, hp);
  playWr = 0; playRd = 0;
  playEos = false; playAbort = false; playInterrupted = false;
  playUnderruns = 0;
  playActive = true;
  xTaskNotifyGive(playTask);
}

// Kucuk-endian 16 bit PCM baytlarini efektten gecirip tampona ekler (tek bayt artigi saklanir).
static int playCarry = -1;
static void playPushBytes(const uint8_t *b, size_t len) {
  size_t w = playWr;
  size_t i = 0;
  if (playCarry >= 0 && len > 0) {
    if (w < PLAY_MAX_SAMPLES) playBuf[w++] = fx.process((int16_t)(playCarry | (b[0] << 8)));
    playCarry = -1;
    i = 1;
  }
  for (; i + 1 < len; i += 2)
    if (w < PLAY_MAX_SAMPLES) playBuf[w++] = fx.process((int16_t)(b[i] | (b[i + 1] << 8)));
  if (i < len) playCarry = b[i];
  __sync_synchronize();
  playWr = w;
}

// Akis bitti: yanki kuyrugunu ekler ve calma bitene kadar bekler. Kesildiyse true.
static bool playFinish() {
  size_t w = playWr;
  for (size_t i = 0; i < fx.tailSamples() && w < PLAY_MAX_SAMPLES; i++) playBuf[w++] = fx.process(0);
  __sync_synchronize();
  playWr = w;
  playEos = true;
  while (playActive) delay(5);
  return playInterrupted;
}

static void playStop() {
  playAbort = true;
  while (playActive) delay(5);
}

// ================================================================== YEDEK SERVISLER
// Yedek sunucuya POST. auth = tam baslik satiri, extra = ek baslik satirlari ("" ya da "...\r\n").
static int altRequest(const char *host, const char *path, const char *auth, const char *extra,
                      const char *ctype, PBuf &body, Body &rb) {
  if (WiFi.status() != WL_CONNECTED) return -10;
  while (apiConnecting) delay(5);
  for (int attempt = 0; attempt < 2; attempt++) {
    bool reused = altFresh(host);
    if (!reused && !altConnect(host)) return -1;
    static char hdr[1024];
    snprintf(hdr, sizeof hdr,
             "POST %s HTTP/1.1\r\nHost: %s\r\n%s\r\n%sContent-Type: %s\r\nContent-Length: %u\r\n\r\n",
             path, host, auth, extra, ctype, (unsigned)body.len);
    if (sendBody(alt, hdr, body)) {
      int code = readHttpHead(alt, rb, 90000);
      if (code > 0) return code;
    }
    alt.stop();
    altHost[0] = 0;
    if (!reused) return -3;
    Log.println("[YEDEK] eski baglanti kopmus, yeniden baglaniliyor...");
  }
  return -3;
}

static void altEnd(Body &rb) {
  if (rb.err || rb.closeAfter || !rb.done) { alt.stop(); altHost[0] = 0; }
  else altLastUse = millis();
}

// Govdeyi tamamen okur; hata ise ekrana yazar.
static int altPost(const char *tag, const char *host, const char *path, const char *auth, const char *extra,
                   const char *ctype, PBuf &body, PBuf &resp) {
  resp.clear();
  Body rb;
  uint32_t t0 = millis();
  int code = altRequest(host, path, auth, extra, ctype, body, rb);
  body.release();
  if (code > 0) {
    static uint8_t tmp[2048];
    int r;
    while ((r = rb.read(tmp, sizeof tmp, 30000)) > 0) resp.add(tmp, r);
    altEnd(rb);
  }
  Log.printf("[YEDEK] %s -> %d (%lu ms)\n", tag, code, millis() - t0);
  if (code != 200 && resp.len) Log.printf("%.*s\n", (int)(resp.len > 300 ? 300 : resp.len), resp.c_str());
  return code;
}

// ---------------------------------------------------------------- ses -> yazi
static bool keyOk(const char *key) { return strlen(key) > 10; }

// Groq / OpenAI: multipart dosya yukleme
static bool sttMultipart(int svc, const char *tag, const char *host, const char *path, const char *auth,
                         const char *model, const uint8_t *wav, size_t wavLen, std::string &out) {
  static const char B[] = "jarvisSinir7f3a";
  PBuf body;
  if (!body.reserve(wavLen + 1024)) return false;
  body.add("--"); body.add(B); body.add("\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\n");
  body.add(model); body.add("\r\n");
  if (strlen(STT_LANGUAGE) > 0) {
    body.add("--"); body.add(B); body.add("\r\nContent-Disposition: form-data; name=\"language\"\r\n\r\n" STT_LANGUAGE "\r\n");
  }
  body.add("--"); body.add(B);
  body.add("\r\nContent-Disposition: form-data; name=\"file\"; filename=\"kayit.wav\"\r\nContent-Type: audio/wav\r\n\r\n");
  body.add(wav, wavLen);
  body.add("\r\n--"); body.add(B); body.add("--\r\n");
  if (body.oom) return false;
  char ct[80];
  snprintf(ct, sizeof ct, "multipart/form-data; boundary=%s", B);
  PBuf resp;
  int code = altPost(tag, host, path, auth, "", ct, body, resp);
  if (code != 200) { notePause(svc, code); return false; }
  JsonDocument doc;
  if (deserializeJson(doc, (const char *)resp.p, resp.len)) return false;
  out = doc["text"] | "";
  return true;
}

// Cloudflare: JSON icinde base64 ses
static bool sttCloudflare(const uint8_t *wav, size_t wavLen, std::string &out) {
  PBuf body;
  if (!body.reserve(wavLen * 4 / 3 + 256)) return false;
  body.add("{\"audio\":\""); body.addB64(wav, wavLen); body.add("\"");
  if (strlen(STT_LANGUAGE) > 0) body.add(",\"language\":\"" STT_LANGUAGE "\"");
  body.add("}");
  if (body.oom) return false;
  PBuf resp;
  int code = altPost("Cloudflare Whisper", "api.cloudflare.com",
                     "/client/v4/accounts/" CF_ACCOUNT_ID "/ai/run/@cf/openai/whisper-large-v3-turbo",
                     "Authorization: Bearer " CF_API_TOKEN, "", "application/json", body, resp);
  if (code != 200) { notePause(S_CF_STT, code); return false; }
  JsonDocument doc;
  if (deserializeJson(doc, (const char *)resp.p, resp.len)) return false;
  out = doc["result"]["text"] | "";
  return true;
}

static bool transcribeAny(const uint8_t *wav, size_t wavLen, std::string &out) {
  if (keyOk(GROQ_API_KEY) && !svcPaused(S_GROQ_STT)) {
    altPreHost = "api.groq.com";
    if (sttMultipart(S_GROQ_STT, "Groq Whisper", "api.groq.com", "/openai/v1/audio/transcriptions",
                     "Authorization: Bearer " GROQ_API_KEY, GROQ_STT_MODEL, wav, wavLen, out)) return true;
  }
  if (keyOk(CF_API_TOKEN) && keyOk(CF_ACCOUNT_ID) && !svcPaused(S_CF_STT)) {
    altPreHost = "api.cloudflare.com";
    if (sttCloudflare(wav, wavLen, out)) return true;
  }
  return false;
}

// ---------------------------------------------------------------- yedek sohbet (goruntu dahil)
struct ChatProv {
  int svc;
  const char *tag, *host, *path, *auth, *model, *effort;  // effort "" = gonderilmez
  bool maxCompletion;                                     // max_completion_tokens (yoksa max_tokens)
  bool enabled;
};
static const ChatProv CHAT_ALTS[] = {
  {S_GROQ, "Groq", "api.groq.com", "/openai/v1/chat/completions", "Authorization: Bearer " GROQ_API_KEY,
   GROQ_CHAT_MODEL, GROQ_EFFORT, true, strlen(GROQ_API_KEY) > 10},
  {S_CF, "Cloudflare", "api.cloudflare.com", "/client/v4/accounts/" CF_ACCOUNT_ID "/ai/v1/chat/completions",
   "Authorization: Bearer " CF_API_TOKEN, CF_CHAT_MODEL, CF_EFFORT, true,
   strlen(CF_API_TOKEN) > 10 && strlen(CF_ACCOUNT_ID) > 10},
  {S_OR, "OpenRouter", "openrouter.ai", "/api/v1/chat/completions", "Authorization: Bearer " OPENROUTER_API_KEY,
   OPENROUTER_MODEL, "", false, strlen(OPENROUTER_API_KEY) > 10},
};
static const int CHAT_ALT_COUNT = sizeof(CHAT_ALTS) / sizeof(CHAT_ALTS[0]);
static bool effortRejected[S_COUNT];  // model "reasoning_effort"u reddederse bir daha gonderilmez

static bool anyAltChat() {
  for (auto &p : CHAT_ALTS) if (p.enabled && !svcPaused(p.svc)) return true;
  return false;
}

// Dusunen modellerin <think>...</think> kismini at
static void stripThink(std::string &s) {
  size_t a;
  while ((a = s.find("<think>")) != std::string::npos) {
    size_t b = s.find("</think>", a);
    s.erase(a, b == std::string::npos ? std::string::npos : b + 8 - a);
  }
  while (!s.empty() && isspace((unsigned char)s[0])) s.erase(0, 1);
}

// (Arduino on-bildirimleri yuzunden struct yerine sira numarasi alir)
static bool altChat(int idx, const std::string &said, const uint8_t *jpg, size_t jpgLen,
                    bool withHistory, std::string &out) {
  const ChatProv &p = CHAT_ALTS[idx];
  for (int attempt = 0; attempt < 2; attempt++) {
    bool effort = strlen(p.effort) > 0 && !effortRejected[p.svc];
    PBuf body;
    body.reserve(4096 + jpgLen * 4 / 3);
    body.add("{\"model\":\""); body.add(p.model); body.add("\",");
    // OpenRouter: ucretsiz model mesgulse sunucu tarafinda siradakine gecer
    if (p.svc == S_OR) body.add("\"models\":[\"" OPENROUTER_MODEL "\",\"nvidia/nemotron-3.5-super-vl:free\",\"openrouter/free\"],\"reasoning\":{\"enabled\":false},");
    body.add(p.maxCompletion ? "\"max_completion_tokens\":" : "\"max_tokens\":");
    body.add(std::to_string(MAX_REPLY_TOKENS));
    if (effort) { body.add(",\"reasoning_effort\":\""); body.add(p.effort); body.add("\""); }
    body.add(",\"messages\":[{\"role\":\"system\",\"content\":\""); body.addEsc(systemPrompt()); body.add("\"}");
    if (withHistory) for (auto &t : history) {
      body.add(",{\"role\":\"user\",\"content\":\""); body.addEsc(t.user);
      body.add("\"},{\"role\":\"assistant\",\"content\":\""); body.addEsc(t.model); body.add("\"}");
    }
    body.add(",{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":\""); body.addEsc(said); body.add("\"}");
    if (jpg) {
      body.add(",{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:image/jpeg;base64,");
      body.addB64(jpg, jpgLen);
      body.add("\",\"detail\":\"low\"}}");  // dusuk ayrinti = az token
    }
    body.add("]}]}");
    if (body.oom) { Log.println("!! Istek icin bellek yok"); return false; }
    PBuf resp;
    char tag[64];
    snprintf(tag, sizeof tag, "%s %s", p.tag, p.model);
    int code = altPost(tag, p.host, p.path, p.auth, "", "application/json", body, resp);
    if (code == 400 && effort) { effortRejected[p.svc] = true; continue; }  // dusunme ayarsiz tekrar dene
    if (code != 200) { notePause(p.svc, code); return false; }
    JsonDocument doc;
    if (deserializeJson(doc, (const char *)resp.p, resp.len)) { Log.println("JSON okunamadi"); return false; }
    out = doc["choices"][0]["message"]["content"] | "";
    stripThink(out);
    if (out.empty()) {
      Log.printf("[YEDEK] %s bos cevap (model %s, bitis %s)\n", p.tag, (const char *)(doc["model"] | "?"),
                    (const char *)(doc["choices"][0]["finish_reason"] | "?"));
      return false;
    }
    if (p.svc == S_OR) Log.printf("[YEDEK] cevaplayan model: %s\n", (const char *)(doc["model"] | "?"));
    altPreHost = p.host;
    return true;
  }
  return false;
}

static bool askAlternatives(const uint8_t *wav, size_t wavLen, const uint8_t *jpg, size_t jpgLen,
                            const std::string &text, bool withHistory, std::string &out) {
  if (!anyAltChat()) return false;
  std::string said = text;
  if (wav) {
    if (!transcribeAny(wav, wavLen, said)) {
      Log.println(">> Ses yaziya dokulemedi (Groq/Cloudflare anahtari yok ya da limitleri dolu).");
      return false;
    }
    Log.printf("[YEDEK] duyulan: %s\n", said.c_str());
    if (said.empty()) said = "(anlaşılmayan ses kaydı)";
  }
  for (int i = 0; i < CHAT_ALT_COUNT; i++) {
    if (!CHAT_ALTS[i].enabled || svcPaused(CHAT_ALTS[i].svc)) continue;
    if (altChat(i, said, jpg, jpgLen, withHistory, out)) {
      if (wav && out.find("<duydum>") == std::string::npos) out = "<duydum>" + said + "</duydum>" + out;
      return true;
    }
  }
  return false;
}

// Sohbet: once Gemini; kotasi dolarsa (ya da hata verirse) siradaki yedege.
static bool askAI(const uint8_t *wav, size_t wavLen, const uint8_t *jpg, size_t jpgLen,
                  const std::string &text, bool withHistory, std::string &out) {
  if (!svcPaused(S_GEMINI)) {
    if (askGemini(wav, wavLen, jpg, jpgLen, text, withHistory, out)) return true;
    if (geminiQuotaOut && anyAltChat()) notePause(S_GEMINI, 429);
  }
  return askAlternatives(wav, wavLen, jpg, jpgLen, text, withHistory, out);
}

// ---------------------------------------------------------------- internet aramasi
#ifndef GROQ_SEARCH_MODEL
#define GROQ_SEARCH_MODEL "openai/gpt-oss-120b"  // Groq'un yerlesik "browser_search" aracini kullanir
#endif
// Groq sunucusu internette arar (browser_search), model sonucu ozetler (ayni Groq anahtari).
static bool webSearch(const std::string &query, const std::string &question, std::string &out) {
  if (!keyOk(GROQ_API_KEY) || svcPaused(S_GROQ_WEB)) return false;
  std::string sys =
      "Sen JARVIS'sin; internette arayıp sonucu sesli okunacak biçimde söylersin. Kullanıcıya \"" USER_TITLE
      "\" de. Şu an: " + nowText() + ", konum Türkiye. Kullanıcının dilinde cevap ver. "
      "Soru birkaç günü ya da birkaç şeyi istiyorsa (ör. haftalık hava durumu) istenen her günü/öğeyi "
      "sırayla, her biri için tek kısa cümleyle ver (en fazla 8 cümle); yoksa en fazla 3 kısa cümle. "
      "Hava durumunda her gün için tek kısa cümle, örnek: \"Çarşamba on altı ile sekiz derece, yağmurlu.\" "
      "Sıcaklık yalnızca Celsius ve tam sayı; Fahrenheit, °, ≈, yüzde işareti ve dönüşüm yazma "
      "(yağış ihtimalini sadece yüksekse \"yağmurlu\" diye söyle). Tek paragraf, satır başı ve tire yok. "
      "Fiyatları para birimiyle, sayıları net ver. Bugünün tarihini ayrıca söyleme. "
      "Markdown, liste işareti, link, kaynak adresi yok. Bulamazsan bunu söyle, uydurma.";
  std::string user = "Soru: " + question + "\nAranacak: " + query;
  PBuf body;
  body.reserve(2048);
  body.add("{\"model\":\"" GROQ_SEARCH_MODEL "\",\"reasoning_effort\":\"low\",\"tools\":[{\"type\":\"browser_search\"}],"
           "\"messages\":[{\"role\":\"system\",\"content\":\"");
  body.addEsc(sys);
  body.add("\"},{\"role\":\"user\",\"content\":\"");
  body.addEsc(user);
  body.add("\"}]}");
  if (body.oom) { Log.println("!! Istek icin bellek yok"); return false; }
  PBuf resp;
  int code = altPost("Groq arama " GROQ_SEARCH_MODEL, "api.groq.com", "/openai/v1/chat/completions",
                     "Authorization: Bearer " GROQ_API_KEY, "", "application/json", body, resp);
  if (code != 200) { notePause(S_GROQ_WEB, code); return false; }
  // cevapta arama sonuclari da var (buyuk): sadece metin okunur
  JsonDocument filter;
  filter["choices"][0]["message"]["content"] = true;
  JsonDocument doc;
  if (deserializeJson(doc, (const char *)resp.p, resp.len, DeserializationOption::Filter(filter))) {
    Log.println("[ARAMA] JSON okunamadi");
    return false;
  }
  std::string txt = doc["choices"][0]["message"]["content"] | "";
  stripThink(txt);
  // kaynak isaretleri (【1†L14-L15】) ve markdown sesli okunmasin
  size_t a;
  while ((a = txt.find("\xE3\x80\x90")) != std::string::npos) {
    size_t b = txt.find("\xE3\x80\x91", a);
    txt.erase(a, b == std::string::npos ? std::string::npos : b + 3 - a);
  }
  out.clear();
  for (char ch : txt) if (ch != '*' && ch != '#' && ch != '`') out += ch;
  while (!out.empty() && isspace((unsigned char)out.back())) out.pop_back();
  return !out.empty();
}

// ---------------------------------------------------------------- ses servisleri
// Anahtarlar config.h'e yazilir; yazilmayan servis atlanir.
#ifndef CARTESIA_API_KEY
#define CARTESIA_API_KEY ""
#endif
#ifndef CARTESIA_MODEL
#define CARTESIA_MODEL "sonic-3.6"
#endif
#ifndef CARTESIA_VOICE_ID
#define CARTESIA_VOICE_ID "c1cfee3d-532d-47f8-8dd2-8e5b2b66bf1d"  // "Taylan" (Turkce erkek)
#endif
#ifndef CARTESIA_VERSION
#define CARTESIA_VERSION "2026-08-14"
#endif
#ifndef FISH_API_KEY
#define FISH_API_KEY ""
#endif
#ifndef FISH_MODEL
#define FISH_MODEL "s3-pro-free"  // ucretsiz; alternatif: "s2.1-pro-free"
#endif
#ifndef FISH_VOICE_ID
#define FISH_VOICE_ID "241fac3c0dd14046a1f31816d9cdcc6d"  // "TURKCE ERKEK SES" (temiz kayit, otoriter; olculen gurultu -78 dBFS)
#endif

static void startPlay(bool &started, uint32_t &firstMs, uint32_t t0) {
  if (started) return;
  playCarry = -1;
  playBegin(24000);
  started = true;
  firstMs = millis() - t0;
}

static NetworkClientSecure tts;  // Fish Audio icin ayri, onceden kurulan baglanti
static uint32_t ttsLastUse = 0;
static volatile bool ttsConnecting = false;

// Baglantiyi kapatir (alt ya da tts, cevabin geldigi hangisiyse).
static void dropConn(Body &rb) {
  if (rb.c == &tts) tts.stop();
  else { alt.stop(); altHost[0] = 0; }
}

static void connEnd(Body &rb) {
  if (rb.c != &tts) { altEnd(rb); return; }
  if (rb.err || rb.closeAfter || !rb.done) tts.stop();
  else ttsLastUse = millis();
}

static int finishPlay(const char *tag, Body &rb, bool started, bool &interrupted, uint32_t firstMs, uint32_t t0) {
  if (interrupted) { dropConn(rb); playStop(); Log.println("[YEDEK] konusma kesildi"); return 200; }
  connEnd(rb);
  if (!started) { Log.printf("[YEDEK] %s: cevapta ses yok\n", tag); return -4; }
  Log.printf("[YEDEK] %s -> ilk ses %lu ms, toplam %lu ms, %.1f sn ses\n", tag, firstMs, millis() - t0,
                (float)playWr / 24000);
  interrupted = playFinish();
  if (playUnderruns) Log.printf("[SES] veri %lu kez gecikti (Wi-Fi zayif olabilir, RSSI %d)\n", (unsigned long)playUnderruns, WiFi.RSSI());
  return 200;
}

static int readErr(const char *tag, int code, Body &rb) {
  PBuf resp;
  if (code > 0) {
    static uint8_t tmp[1024];
    int r;
    while ((r = rb.read(tmp, sizeof tmp, 10000)) > 0) resp.add(tmp, r);
    dropConn(rb);
  }
  Log.printf("[YEDEK] %s -> %d %.*s\n", tag, code, (int)(resp.len > 300 ? 300 : resp.len), resp.c_str());
  return code;
}

// Ham 24 kHz 16 bit PCM akisini calar
static int playRawPcm(const char *tag, Body &rb, uint32_t t0, bool &interrupted) {
  static uint8_t net[2048];
  bool started = false;
  uint32_t firstMs = 0;
  for (;;) {
    if (started && playInterrupted) { interrupted = true; break; }
    int r = rb.read(net, sizeof net, 20000);
    if (r <= 0) break;
    startPlay(started, firstMs, t0);
    playPushBytes(net, r);
  }
  return finishPlay(tag, rb, started, interrupted, firstMs, t0);
}

// ElevenLabs: ham 24 kHz PCM akisi (ucretsiz plan, kart istemez)
static int elevenSpeak(const std::string &text, bool &interrupted) {
  PBuf body;
  body.add("{\"model_id\":\"" ELEVEN_MODEL "\"");
  if (strlen(STT_LANGUAGE) > 0) body.add(",\"language_code\":\"" STT_LANGUAGE "\"");
  body.add(",\"text\":\""); body.addEsc(text); body.add("\"}");
  uint32_t t0 = millis();
  Body rb;
  int code = altRequest("api.elevenlabs.io", "/v1/text-to-speech/" ELEVEN_VOICE_ID "/stream?output_format=pcm_24000",
                        "xi-api-key: " ELEVEN_API_KEY, "", "application/json", body, rb);
  body.release();
  if (code != 200) return readErr("ElevenLabs", code, rb);
  return playRawPcm("ElevenLabs", rb, t0, interrupted);
}

// Cartesia Sonic: ham 24 kHz PCM akisi (ayda 20.000 kredi, kart istemez)
static int cartesiaSpeak(const std::string &text, bool &interrupted) {
  PBuf body;
  body.add("{\"model_id\":\"" CARTESIA_MODEL "\",\"voice\":\"" CARTESIA_VOICE_ID "\"");
  if (strlen(STT_LANGUAGE) > 0) body.add(",\"language\":\"" STT_LANGUAGE "\"");
  body.add(",\"output_format\":{\"container\":\"raw\",\"encoding\":\"pcm_s16le\",\"sample_rate\":24000}");
  body.add(",\"transcript\":\""); body.addEsc(text); body.add("\"}");
  uint32_t t0 = millis();
  Body rb;
  int code = altRequest("api.cartesia.ai", "/tts/bytes", "Authorization: Bearer " CARTESIA_API_KEY,
                        "Cartesia-Version: " CARTESIA_VERSION "\r\n", "application/json", body, rb);
  body.release();
  if (code != 200) return readErr("Cartesia", code, rb);
  return playRawPcm("Cartesia", rb, t0, interrupted);
}

#define FISH_HOST "api.fish.audio"

static bool ttsFresh() { return tts.connected() && millis() - ttsLastUse < API_IDLE_MS; }

static bool ttsConnect() {
  tts.stop();
  tts.useBuiltinCACertBundle();
  tts.setHandshakeTimeout(20);
  uint32_t t0 = millis();
  bool ok = tts.connect(FISH_HOST, 443);
  ttsLastUse = millis();
  Log.printf("[SES] " FISH_HOST " TLS %s (%lu ms)\n", ok ? "kuruldu" : "BASARISIZ", millis() - t0);
  return ok;
}

// Kullanici konusurken / sohbet cevabi beklenirken cagrilir (arka plan gorevi).
static portMUX_TYPE ttsMux = portMUX_INITIALIZER_UNLOCKED;
// Iki gorev ayni anda baglanmaya kalkmasin: bayragi atomik olarak alir.
static bool ttsClaim() {
  portENTER_CRITICAL(&ttsMux);
  bool ok = !ttsConnecting;
  if (ok) ttsConnecting = true;
  portEXIT_CRITICAL(&ttsMux);
  return ok;
}

static void ttsPreconnect() {
  if (!keyOk(FISH_API_KEY) || svcPaused(S_FISH) || ttsFresh() || !ttsClaim()) return;
  ttsConnect();
  ttsConnecting = false;
}

static void ttsPreTask(void *) { ttsConnect(); ttsConnecting = false; vTaskDelete(nullptr); }

// Sohbet cevabi beklenirken ses baglantisini paralel kurar (yazili sorularda da).
// Bayrak gorev baslamadan kurulur: fishSpeak bu sirada baglantiya dokunmaz.
static void ttsPreconnectAsync() {
  if (!keyOk(FISH_API_KEY) || svcPaused(S_FISH) || ttsFresh() || WiFi.status() != WL_CONNECTED || !ttsClaim()) return;
  if (xTaskCreatePinnedToCore(ttsPreTask, "ttsc", 12288, nullptr, 1, nullptr, 0) != pdPASS) ttsConnecting = false;
}

// Fish istegi kendi baglantisinda; baglanti bayatsa bir kez yeniden kurulur.
static int ttsRequest(const char *path, const char *auth, const char *extra, PBuf &body, Body &rb) {
  if (WiFi.status() != WL_CONNECTED) return -10;
  while (ttsConnecting) delay(5);
  for (int attempt = 0; attempt < 2; attempt++) {
    bool reused = ttsFresh();
    if (!reused && !ttsConnect()) return -1;
    static char hdr[1024];
    snprintf(hdr, sizeof hdr,
             "POST %s HTTP/1.1\r\nHost: " FISH_HOST "\r\n%s\r\n%sContent-Type: application/json\r\nContent-Length: %u\r\n\r\n",
             path, auth, extra, (unsigned)body.len);
    if (sendBody(tts, hdr, body)) {
      int code = readHttpHead(tts, rb, 90000);
      if (code > 0) return code;
    }
    tts.stop();
    if (!reused) return -3;
    Log.println("[SES] Fish baglantisi kopmus, yeniden baglaniliyor...");
  }
  return -3;
}

// Fish Audio: ham 24 kHz PCM akisi (ucretsiz gelistirici modeli)
static int fishSpeak(const std::string &text, bool &interrupted) {
  PBuf body;
  body.add("{\"format\":\"pcm\",\"sample_rate\":24000,\"latency\":\"low\",\"normalize\":true");
  if (strlen(FISH_VOICE_ID) > 0) body.add(",\"reference_id\":\"" FISH_VOICE_ID "\"");
  body.add(",\"text\":\""); body.addEsc(text); body.add("\"}");
  uint32_t t0 = millis();
  Body rb;
  int code = ttsRequest("/v1/tts", "Authorization: Bearer " FISH_API_KEY, "model: " FISH_MODEL "\r\n", body, rb);
  body.release();
  if (code != 200) return readErr("Fish Audio", code, rb);
  return playRawPcm("Fish Audio", rb, t0, interrupted);
}

// Konusur; BOOT'a basilarak kesilirse true dondurur.
static bool speak(const std::string &text) {
  std::string t = cleanForSpeech(text);
  if (t.empty()) return false;
  if (!playBuf) { Log.println("!! Calma tamponu yok (PSRAM?)"); return false; }
  struct { int svc; const char *key; int (*fn)(const std::string &, bool &); } chain[] = {
    // Ses hep ayni kalsin: Fish (sinirsiz) her zaman konusur; digerleri sadece Fish cevap vermezse.
    {S_FISH, FISH_API_KEY, fishSpeak},              // olculen ilk ses ~1,8 sn
    {S_ELEVEN, ELEVEN_API_KEY, elevenSpeak},        // acil yedek (~1,6 sn, ayda ~20 dk)
    {S_CARTESIA, CARTESIA_API_KEY, cartesiaSpeak},  // anahtar girilirse son yedek
  };
  for (auto &c : chain) {
    if (!keyOk(c.key) || svcPaused(c.svc)) continue;
    bool interrupted = false;
    int code = c.fn(t, interrupted);
    if (code == 200) return interrupted;
    notePause(c.svc, code);
  }
  errorBeep();
  return false;
}

// ================================================================== BIR KONUSMA TURU
static void processTurn(const uint8_t *wav, size_t wavLen, const std::string &text) {
  led(true);
  ttsPreconnectAsync();
  std::string raw;
  if (!askAI(wav, wavLen, nullptr, 0, text, true, raw)) {
    led(false);
    errorBeep();
    return;
  }
  std::string heard = tagValue(raw, "duydum");
  std::string action = tagValue(raw, "eylem");
  std::string reply = tagValue(raw, "cevap");
  if (reply.empty() && heard.empty() && action.empty()) reply = raw;  // etiketsiz cevap
  std::string userText = !text.empty() ? text : (heard.empty() ? "(sesli mesaj)" : heard);
  Log.printf("\nSIZ    : %s\n", userText.c_str());
  if (!action.empty() && action != "yok") Log.printf("EYLEM  : %s\n", action.c_str());

  if (action.rfind("foto", 0) == 0) {
    camera_fb_t *fb = takePhoto();
    if (!fb) {
      reply = "Üzgünüm " USER_TITLE ", kameraya erişemiyorum.";
    } else {
      Log.printf("[KAMERA] %u bayt\n", fb->len);
      pcSendPhoto(fb->buf, fb->len, userText);  // bilgisayar bagliysa arayuzde de gorunsun
      // gecmis gonderilmez (token tasarrufu); soru fotografla birlikte gider
      std::string q = "Soru: \"" + userText + "\". Ekteki kamera fotoğrafına bakarak cevap ver; eylem foto olmasın.";
      std::string raw2;
      bool ok = askAI(nullptr, 0, fb->buf, fb->len, q, false, raw2);
      esp_camera_fb_return(fb);
      if (ok) {
        reply = tagValue(raw2, "cevap");
        if (reply.empty()) reply = raw2;
      } else {
        reply = "Fotoğrafı değerlendiremedim " USER_TITLE ".";
      }
    }
  } else if (action.rfind("ara", 0) == 0) {
    std::string q = action.size() > 4 ? action.substr(4) : userText;
    while (!q.empty() && isspace((unsigned char)q[0])) q.erase(0, 1);
    if (q.empty()) q = userText;
    Log.printf("[ARAMA] %s\n", q.c_str());
    led(true);
    std::string found;
    if (webSearch(q, userText, found)) reply = found;
    else reply = "Şu an internette arama yapamıyorum " USER_TITLE ".";
  } else if (action.rfind("pc:", 0) == 0) {
    // "ac Hesap Makinesi && yaz 3*4=" gibi birden cok adim sirayla calisir
    std::string all = action.substr(3), msg, said;
    bool ok = true, readOut = false;
    led(true);
    for (size_t pos = 0; ok && pos <= all.size();) {
      size_t amp = all.find("&&", pos);
      std::string step = all.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
      pos = amp == std::string::npos ? all.size() + 1 : amp + 2;
      while (!step.empty() && isspace((unsigned char)step[0])) step.erase(0, 1);
      while (!step.empty() && isspace((unsigned char)step.back())) step.pop_back();
      if (step.empty()) continue;
      size_t sp = step.find(' ');
      std::string verb = step.substr(0, sp), arg = sp == std::string::npos ? "" : step.substr(sp + 1);
      ok = pcCommand(verb, arg, msg, (verb == "komut" || verb == "guc") ? 32000 : 9000);
      if (verb == "bilgi" || verb == "komut") { readOut = true; said += msg + " "; }
      if (ok && verb == "ac" && pos <= all.size()) delay(1200);  // uygulama acilip odaklansin
    }
    // basarisizsa ya da bilgi istendiyse bilgisayarin cevabi okunur; yoksa modelin kisa onayi
    if (!ok) reply = msg;
    else if (readOut) reply = said;
    else if (reply.empty()) reply = msg;
  } else if (action.rfind("ses:", 0) == 0) {
    int v = atoi(action.c_str() + 4);
    volumePct = v < 0 ? 0 : (v > 100 ? 100 : v);
    prefs.putInt("vol", volumePct);
    Log.printf("[SES] seviye %d\n", volumePct);
  }

  Log.printf("JARVIS : %s\n\n", reply.c_str());
  // gecmiste uzun cevaplar kisaltilir: her istekte tekrar gonderilir
  history.push_back({userText.substr(0, 200), reply.size() > 300 ? reply.substr(0, 300) + "..." : reply});
  while (history.size() > HISTORY_TURNS) history.erase(history.begin());
  led(false);
  speak(reply);
}

// ================================================================== KURULUM
// Uygulamadan (Bluetooth) kaydedilen ag; yoksa config.h'deki.
static String wifiSsid, wifiPass;

static bool connectWifi(uint32_t timeoutMs) {
  if (WiFi.status() == WL_CONNECTED) return true;
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);  // daha dusuk gecikme
  WiFi.begin(wifiSsid.c_str(), wifiPass.c_str());
  Log.printf("[WIFI] %s agina baglaniliyor", wifiSsid.c_str());
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < timeoutMs) {
    led((millis() / 250) % 2);
    delay(250);
    Log.print('.');
  }
  led(false);
  bool ok = WiFi.status() == WL_CONNECTED;
  if (ok) Log.printf(" tamam, IP %s\n", WiFi.localIP().toString().c_str());
  else Log.println(" BASARISIZ (ag adi / sifre yanlis ya da ag kapsama disinda)");
  return ok;
}

// TLS (mbedTLS) tamponlari varsayilan olarak sadece kit dahili bellekten alinir.
// 1 KB ve ustu PSRAM'e: dahili bellek uyandirma, Wi-Fi ve web sunucusuna kalir.
static void *tlsCalloc(size_t n, size_t size) {
  void *p = n * size >= 1024 ? heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : nullptr;
  return p ? p : heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}
static void tlsFree(void *p) { heap_caps_free(p); }

static void memReport(const char *at) {
  Log.printf("[BELLEK] %-22s bos %u KB, en buyuk blok %u KB\n", at,
             heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024,
             heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024);
}

void setup() {
  Serial.begin(115200);
  Log.begin();
  mbedtls_platform_set_calloc_free(tlsCalloc, tlsFree);
  pinMode(PIN_BUTTON, INPUT_PULLUP);
  pinMode(PIN_LED, OUTPUT);
  led(false);
  delay(500);
  Log.println("\n=== J.A.R.V.I.S. (bagimsiz ESP32 surumu) ===");

  if (!psramFound()) Log.println("!! PSRAM YOK: Arduino IDE > Tools > PSRAM > OPI PSRAM secin");
  recRaw = (uint8_t *)ps_malloc(44 + REC_MAX * 2);
  recPcm = (int16_t *)(recRaw + 44);
  if (!recRaw) Log.println("!! Kayit tamponu ayrilamadi");

  prefs.begin("jarvis", false);
  volumePct = prefs.getInt("vol", DEFAULT_VOLUME);
  chatModelIdx = constrain(prefs.getInt("chat", 0), 0, CHAT_MODEL_COUNT - 1);  // son calisan modeller
  wifiSsid = prefs.getString("ssid", WIFI_SSID);
  wifiPass = prefs.getString("pass", WIFI_PASSWORD);

  i2sMic.setPinsPdmRx(PIN_PDM_CLK, PIN_PDM_DATA);
  if (!i2sMic.begin(I2S_MODE_PDM_RX, MIC_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO))
    Log.println("!! Mikrofon baslatilamadi");
  i2sSpk.setPins(PIN_I2S_BCLK, PIN_I2S_LRC, PIN_I2S_DIN);
  if (!i2sSpk.begin(I2S_MODE_STD, spkRate, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO))
    Log.println("!! Hoparlor (I2S) baslatilamadi");

  playBuf = (int16_t *)ps_malloc(PLAY_MAX_SAMPLES * sizeof(int16_t));
  if (!playBuf || !fx.alloc(ps_malloc)) Log.println("!! Calma tamponu ayrilamadi");
  xTaskCreatePinnedToCore(playerTask, "play", 4096, nullptr, 3, &playTask, 0);
  if (prefs.getBool("setup", false)) runBleSetup("/wifi komutuyla istendi");  // geri donmez

  cameraOk = setupCamera();
  beep(660, 80); beep(990, 80);

  if (strstr(GEMINI_API_KEY, "BURAYA")) Log.println("!! config.h icine GEMINI_API_KEY yazin");
  if (connectWifi(20000)) {
    configTzTime(TIMEZONE, "pool.ntp.org", "time.google.com");
    // Kurulum modu artik gerekmez: Bluetooth'a ayrilan ~36 KB TLS icin geri verilir (/wifi yeniden baslatir).
    btMemRelease(BT_MODE_BLE);
    webBegin();
    pcLinkBegin();  // jarvis_pc uygulamasini bul ve baglan
    Log.printf("[WEB] Canli log: uygulama ya da tarayici -> http://%s/  (jarvis.local)\n", WiFi.localIP().toString().c_str());
#if BOOT_GREETING
    speak("Tüm sistemler çevrimiçi, " USER_TITLE ".");
#else
    beep(523, 90); beep(784, 90); beep(1047, 140);  // TTS kotasi harcamadan "hazir" sesi
#endif
  } else {
    errorBeep();
    runBleSetup("Wi-Fi'ye baglanilamadi");  // telefondan yeni ag secilir; geri donmez
  }
  wakeBegin();
  memReport("uyandirma sonrasi");
  Log.println("Hazir. \"Jarvis\" deyin, BOOT dugmesini basili tutup konusun ya da buraya yazin (/yardim).");
}

// ================================================================== ANA DONGU
static void handleSerial(String line) {
  line.trim();
  if (line.isEmpty()) return;
  if (line == "/yardim") {
    Log.println("/sifirla  hafizayi sil\n/foto     kameraya bak ve anlat\n/ses N    ses seviyesi 0-100\n"
                   "/test     hoparlor testi (ton calar)\n/mic [N]  mikrofon + \"Jarvis\" algilama testi (N sn)\n/kazanc N uyandirma kazanci (vars. 12)\n/esik X   WakeNet esigi 0.3-0.95\n/durum    sistem durumu (servis numaralariyla)\n/atla N   N numarali servisi 15 dk atla (yedekleri denemek icin)\n/hazirla  atlanan tum servisleri yeniden ac\n/wifi     Bluetooth Wi-Fi kurulum moduna gec (telefon uygulamasi)\n/pc [islem deger]  bilgisayar baglantisi durumu / komut (or. /pc ac not defteri)\nDiger her sey JARVIS'e soru olarak gider.");
  } else if (line == "/wifi") {
    Log.println("Bluetooth Wi-Fi kurulum moduna geciliyor (kart yeniden baslar)...");
    prefs.putBool("setup", true);
    delay(500);
    ESP.restart();
  } else if (line.startsWith("/pc")) {
    String r = line.substring(3);
    r.trim();
    if (r.isEmpty()) { Log.printf("Bilgisayar: %s\n", pcStatus()); return; }
    int sp = r.indexOf(' ');
    std::string verb = (sp < 0 ? r : r.substring(0, sp)).c_str(), arg = sp < 0 ? "" : r.substring(sp + 1).c_str();
    std::string msg;
    pcCommand(verb, arg, msg, 32000);
  } else if (line == "/sifirla") {
    history.clear();
    Log.println("Hafiza silindi.");
  } else if (line == "/foto") {
    processTurn(nullptr, 0, "Kameraya bak ve ne gördüğünü kısaca anlat.");
  } else if (line.startsWith("/ses ")) {
    volumePct = constrain(line.substring(5).toInt(), 0, 100);
    prefs.putInt("vol", volumePct);
    beep(880, 120);
    Log.printf("Ses: %d\n", volumePct);
#if WAKE_WORD
  } else if (line.startsWith("/kazanc ")) {
    float g = line.substring(8).toFloat();
    if (g >= 1 && g <= 64) { srGain = g; prefs.putFloat("wgain", g); }
    Log.printf("Uyandirma kazanci: %.0f\n", (float)srGain);
  } else if (line.startsWith("/esik ")) {
    float t = line.substring(6).toFloat();
    if (srOn && t >= 0.3f && t <= 0.95f) {
      afe->set_wakenet_threshold(afeData, 1, t);
      prefs.putFloat("wthr", t);
      Log.printf("WakeNet esigi: %.2f (dusuk = daha kolay uyanir; varsayilan ~0.63)\n", t);
    } else Log.println("Esik 0.30-0.95 arasi olmali.");
#endif
  } else if (line == "/test") {
    Log.printf("Hoparlor testi: ~2 sn yukselen ton (ses %d). Duyulmuyorsa kablolamayi kontrol edin.\n", volumePct);
    for (int f = 300; f <= 1500; f += 100) beep(f, 150, 12000);
    Log.println("Test bitti.");
  } else if (line.startsWith("/atla ")) {
    int n = line.substring(6).toInt();
    if (n < 1 || n > S_COUNT) { Log.println("Numara /durum listesinden olmali."); return; }
    pauseUntil[n - 1] = millis() + PAUSE_MS;
    Log.printf("%s 15 dk atlanacak (/hazirla ile geri acilir).\n", SVC_NAME[n - 1]);
  } else if (line == "/hazirla") {
    for (int i = 0; i < S_COUNT; i++) pauseUntil[i] = 0;
    Log.println("Tum servisler yeniden acik.");
  } else if (line == "/durum") {
    Log.printf("WiFi: %s  RSSI %d | PSRAM bos: %u KB | Heap bos: %u KB | Kamera: %s | Ses: %d | Hafiza: %u tur\n",
                  WiFi.isConnected() ? "bagli" : "YOK", WiFi.RSSI(), ESP.getFreePsram() / 1024,
                  ESP.getFreeHeap() / 1024, cameraOk ? "var" : "YOK", volumePct, (unsigned)history.size());
    Log.printf("Gemini sohbet: %s | Bilgisayar: %s\n", CHAT_MODELS[chatModelIdx], pcStatus());
    const bool keyOn[S_COUNT] = {
      true, keyOk(GROQ_API_KEY), keyOk(CF_API_TOKEN) && keyOk(CF_ACCOUNT_ID), keyOk(OPENROUTER_API_KEY),
      keyOk(GROQ_API_KEY), keyOk(CF_API_TOKEN) && keyOk(CF_ACCOUNT_ID),
      keyOk(CARTESIA_API_KEY), keyOk(ELEVEN_API_KEY), keyOk(FISH_API_KEY), keyOk(GROQ_API_KEY),
    };
    for (int i = 0; i < S_COUNT; i++) {
      if (!keyOn[i]) { Log.printf("  %d %-20s anahtar yok\n", i + 1, SVC_NAME[i]); continue; }
      if (svcPaused(i)) Log.printf("  %d %-20s MOLADA (%lu dk kaldi)\n", i + 1, SVC_NAME[i], (pauseUntil[i] - millis()) / 60000 + 1);
      else Log.printf("  %d %-20s hazir\n", i + 1, SVC_NAME[i]);
    }
  } else {
    processTurn(nullptr, 0, std::string(line.c_str()));
  }
}

void loop() {
  static uint32_t lastWifiTry = 0;
  if (WiFi.status() != WL_CONNECTED && millis() - lastWifiTry > 15000) {
    lastWifiTry = millis();
    connectWifi(8000);
  }

  if (buttonDown()) {
    delay(20);
    if (!buttonDown()) return;  // parazit
    apiPreconnect();  // konusurken TLS baglantisini hazirla
    wakePause();
    beep(1200, 50, 6000);
    size_t n = recordWhileHeld();
    beep(800, 50, 6000);
    size_t raw = n;
    if (n >= MIC_RATE * 4 / 10) n = trimSilence(n);
    Log.printf("[KAYIT] %.1f sn (sessizlik kirpildi: %.1f sn)\n", (float)n / MIC_RATE, (float)(raw - n) / MIC_RATE);
    if (n >= MIC_RATE * 4 / 10) {
      writeWavHeader(recRaw, n, MIC_RATE);
      processTurn(recRaw, 44 + n * 2, "");
    } else {
      Log.println("Cok kisa, yok sayildi.");
    }
    wakeResume();
    return;
  }

  if (wakeHeard) {
    wakePause();
    Log.println("\n[UYANDIRMA] \"Jarvis\" duyuldu, dinliyorum...");
    apiPreconnect();
    beep(1200, 60, 6000);
    size_t n = recordUntilSilence();
    beep(800, 50, 6000);
    if (n >= MIC_RATE * 4 / 10) {
      size_t raw = n;
      n = trimSilence(n);
      Log.printf("[KAYIT] %.1f sn (sessizlik kirpildi: %.1f sn)\n", (float)n / MIC_RATE, (float)(raw - n) / MIC_RATE);
      writeWavHeader(recRaw, n, MIC_RATE);
      processTurn(recRaw, 44 + n * 2, "");
    } else {
      Log.println("Konusma duyulmadi.");
    }
    wakeResume();
    return;
  }

  String line;
  bool fromWeb = false;
  if (Serial.available()) line = Serial.readStringUntil('\n');
  else fromWeb = webCmdTake(line);
  if (line.length()) {
    line.trim();
    if (fromWeb) Log.printf("\n> %s\n", line.c_str());  // uygulamada ne gonderildigi gorunsun
    if (line.startsWith("/mic")) {  // tani: dinleme acik kalmali
      int secs = line.length() > 5 ? line.substring(5).toInt() : 10;
      srDiag(secs < 1 ? 10 : (secs > 60 ? 60 : secs));
    } else {
      wakePause();  // JARVIS kendi sesiyle uyanmasin
      handleSerial(line);
      wakeResume();
    }
  }
  delay(10);
}
