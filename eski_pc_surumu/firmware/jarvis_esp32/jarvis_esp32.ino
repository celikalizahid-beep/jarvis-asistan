/*
 * JARVIS - XIAO ESP32S3 Sense istemcisi
 * --------------------------------------
 *  - Dahili PDM mikrofon  -> sesi BLE ile PC'ye gonderir (IMA ADPCM, 16 kHz)
 *  - OV5640 kamera        -> PC isteyince JPEG fotograf ceker ve gonderir
 *  - MAX98357A amfi       -> PC'den gelen JARVIS sesini calar
 *  - BOOT dugmesi (GPIO0) -> bas-konus (basili tut, konus, birak)
 *
 * Arduino IDE ayarlari:
 *   Kart      : "XIAO_ESP32S3"
 *   PSRAM     : "OPI PSRAM"          (ZORUNLU: kamera ve ses tamponu PSRAM'de)
 *   Partition : "Huge APP (3MB No OTA/1MB SPIFFS)"
 *   Kutuphane : NimBLE-Arduino 2.x (Library Manager)
 *
 * Kablolama (MAX98357A):
 *   GPIO2 (D1) -> BCLK,  GPIO3 (D2) -> LRC,  GPIO4 (D3) -> DIN,  5V -> Vin,  GND -> GND
 */

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <ESP_I2S.h>
#include "esp_camera.h"
#include "adpcm.h"

// ------------------------------------------------------------------ Pinler
#define PIN_I2S_BCLK 2   // D1
#define PIN_I2S_LRC 3    // D2
#define PIN_I2S_DIN 4    // D3
#define PIN_PDM_CLK 42   // Sense karti dahili mikrofon
#define PIN_PDM_DATA 41
#define PIN_BUTTON 0     // BOOT dugmesi (aktif LOW)
#define PIN_LED 21       // Kullanici LED'i (aktif LOW)

// XIAO ESP32S3 Sense kamera konnektoru (OV2640/OV3660/OV5640 ayni pinler)
#define CAM_PIN_PWDN -1
#define CAM_PIN_RESET -1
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

// ------------------------------------------------------------------ Ayarlar
#define DEVICE_NAME "JARVIS-S3"
#define SAMPLE_RATE 16000
#define MIC_GAIN 4               // PDM mikrofon sessiz; yazilim kazanci
#define MIC_FRAME 512            // 32 ms
#define MAX_BUTTON_REC_MS 30000
#define PLAY_BUF_SIZE (2 * 1024 * 1024)  // ~250 sn ADPCM, PSRAM'de
#define PLAY_PREBUFFER 4000              // 0.5 sn ADPCM birikince calmaya basla

#define SVC_UUID "a7c3e000-4a52-5653-9f00-6a6172766973"
#define TX_UUID  "a7c3e001-4a52-5653-9f00-6a6172766973"  // ESP -> PC (notify)
#define RX_UUID  "a7c3e002-4a52-5653-9f00-6a6172766973"  // PC -> ESP (write)

// ESP -> PC paket tipleri
enum : uint8_t {
  P_AUDIO_START = 0x01, P_AUDIO_DATA = 0x02, P_AUDIO_END = 0x03,
  P_IMG_START = 0x10, P_IMG_DATA = 0x11, P_IMG_END = 0x12, P_IMG_ERROR = 0x13,
  P_LOG = 0x20, P_PLAY_DONE = 0x21, P_HELLO = 0x22,
};
// PC -> ESP komutlari
enum : uint8_t {
  C_PLAY_START = 0x81, C_PLAY_DATA = 0x82, C_PLAY_END = 0x83, C_PLAY_STOP = 0x84,
  C_CAPTURE = 0x90, C_MIC_ON = 0x91, C_MIC_OFF = 0x92, C_VOLUME = 0xA1,
};

// ------------------------------------------------------------------ Durum
I2SClass i2sMic;   // once baslatilir -> I2S0 (PDM RX yalnizca I2S0'da var)
I2SClass i2sSpk;

NimBLEServer *bleServer = nullptr;
NimBLECharacteristic *txChar = nullptr;
volatile bool bleConnected = false;
volatile bool bleSubscribed = false;
volatile uint16_t peerMtu = 23;
volatile bool helloPending = false;

bool cameraOk = false;
volatile bool captureRequested = false;
volatile uint8_t captureFrameSize = 0;

// Mikrofon
volatile bool pcMicRequest = false;   // PC "dinle" dedi
bool micStreaming = false;
uint8_t micSource = 0;                // 0 = dugme, 1 = PC
uint32_t micStartMs = 0;
AdpcmState micEnc;
float hpPrevIn = 0, hpPrevOut = 0;

// Oynatma (BLE gorevi yazar, oynatma gorevi okur)
uint8_t *playBuf = nullptr;
volatile size_t playWrite = 0;
volatile bool playEnded = true;
volatile bool playAbort = false;
volatile uint32_t playSession = 0;
volatile bool isPlaying = false;
volatile bool playDonePending = false;
volatile uint8_t volumePct = 70;
volatile uint32_t playSampleRate = SAMPLE_RATE;

// ------------------------------------------------------------------ BLE gonderim
// Tum bildirimler loop() icinden gonderilir (tek gonderici -> sira korunur).
static void sendPacket(uint8_t type, const uint8_t *data, size_t len) {
  if (!bleConnected || !bleSubscribed) return;
  static uint8_t buf[520];
  size_t maxPayload = (size_t)peerMtu - 3 - 1;
  if (maxPayload > sizeof(buf) - 1) maxPayload = sizeof(buf) - 1;
  if (maxPayload < 1) maxPayload = 1;
  size_t off = 0;
  do {
    size_t n = len - off;
    if (n > maxPayload) n = maxPayload;
    buf[0] = type;
    if (n) memcpy(buf + 1, data + off, n);
    uint32_t t0 = millis();
    while (!txChar->notify(buf, n + 1)) {   // tikaniklik: bekle ve tekrar dene
      if (!bleConnected || millis() - t0 > 2000) return;
      delay(2);
    }
    off += n;
  } while (off < len);
}

static void sendLog(const char *msg) { sendPacket(P_LOG, (const uint8_t *)msg, strlen(msg)); }

static void put32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static uint32_t get32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

// ------------------------------------------------------------------ BLE geri cagirmalar
class ServerCB : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *s, NimBLEConnInfo &info) override {
    bleConnected = true;
    peerMtu = info.getMTU();
    // Daha kisa baglanti araligi = daha yuksek veri hizi (7.5-15 ms)
    s->updateConnParams(info.getConnHandle(), 6, 12, 0, 300);
    s->setDataLen(info.getConnHandle(), 251);
    Serial.printf("[BLE] Baglandi: %s\n", info.getAddress().toString().c_str());
  }
  void onDisconnect(NimBLEServer *s, NimBLEConnInfo &info, int reason) override {
    bleConnected = false;
    bleSubscribed = false;
    pcMicRequest = false;
    peerMtu = 23;
    playAbort = true;
    Serial.printf("[BLE] Baglanti koptu (%d), reklam yeniden basliyor\n", reason);
    NimBLEDevice::startAdvertising();
  }
  void onMTUChange(uint16_t mtu, NimBLEConnInfo &info) override {
    peerMtu = mtu;
    Serial.printf("[BLE] MTU = %u\n", mtu);
  }
};

class TxCB : public NimBLECharacteristicCallbacks {
  void onSubscribe(NimBLECharacteristic *c, NimBLEConnInfo &info, uint16_t subValue) override {
    bleSubscribed = subValue != 0;
    if (bleSubscribed) helloPending = true;
  }
};

class RxCB : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic *c, NimBLEConnInfo &info) override {
    NimBLEAttValue v = c->getValue();
    const uint8_t *d = v.data();
    size_t len = v.length();
    if (len < 1) return;
    uint8_t cmd = d[0];
    d++; len--;
    switch (cmd) {
      case C_PLAY_START:
        playSampleRate = (len >= 4) ? get32(d) : SAMPLE_RATE;
        playAbort = false;
        playEnded = false;
        playWrite = 0;
        playSession = playSession + 1;
        isPlaying = true;
        break;
      case C_PLAY_DATA:
        if (playBuf && !playEnded && playWrite + len <= PLAY_BUF_SIZE) {
          memcpy(playBuf + playWrite, d, len);
          playWrite += len;
        }
        break;
      case C_PLAY_END:
        playEnded = true;
        break;
      case C_PLAY_STOP:
        playAbort = true;
        break;
      case C_CAPTURE:
        captureFrameSize = len >= 1 ? d[0] : 0;
        captureRequested = true;
        break;
      case C_MIC_ON:
        pcMicRequest = true;
        break;
      case C_MIC_OFF:
        pcMicRequest = false;
        break;
      case C_VOLUME:
        if (len >= 1) volumePct = d[0] > 100 ? 100 : d[0];
        break;
    }
  }
};

static void setupBle() {
  NimBLEDevice::init(DEVICE_NAME);
  NimBLEDevice::setMTU(517);
  NimBLEDevice::setPower(9);  // dBm

  bleServer = NimBLEDevice::createServer();
  bleServer->setCallbacks(new ServerCB());

  NimBLEService *svc = bleServer->createService(SVC_UUID);
  txChar = svc->createCharacteristic(TX_UUID, NIMBLE_PROPERTY::NOTIFY);
  txChar->setCallbacks(new TxCB());
  NimBLECharacteristic *rx =
      svc->createCharacteristic(RX_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  rx->setCallbacks(new RxCB());
  bleServer->start();

  // Reklam: 128 bit UUID reklamda, isim tarama cevabinda (31 bayt siniri)
  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  NimBLEAdvertisementData advData;
  advData.setFlags(BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP);
  advData.addServiceUUID(SVC_UUID);
  adv->setAdvertisementData(advData);
  NimBLEAdvertisementData scanData;
  scanData.setName(DEVICE_NAME);
  adv->setScanResponseData(scanData);
  adv->start();
  Serial.println("[BLE] Reklam basladi: " DEVICE_NAME);
}

// ------------------------------------------------------------------ Kamera
static bool setupCamera() {
  camera_config_t cfg = {};
  cfg.ledc_channel = LEDC_CHANNEL_0;
  cfg.ledc_timer = LEDC_TIMER_0;
  cfg.pin_d0 = CAM_PIN_D0; cfg.pin_d1 = CAM_PIN_D1; cfg.pin_d2 = CAM_PIN_D2; cfg.pin_d3 = CAM_PIN_D3;
  cfg.pin_d4 = CAM_PIN_D4; cfg.pin_d5 = CAM_PIN_D5; cfg.pin_d6 = CAM_PIN_D6; cfg.pin_d7 = CAM_PIN_D7;
  cfg.pin_xclk = CAM_PIN_XCLK; cfg.pin_pclk = CAM_PIN_PCLK;
  cfg.pin_vsync = CAM_PIN_VSYNC; cfg.pin_href = CAM_PIN_HREF;
  cfg.pin_sccb_sda = CAM_PIN_SIOD; cfg.pin_sccb_scl = CAM_PIN_SIOC;
  cfg.pin_pwdn = CAM_PIN_PWDN; cfg.pin_reset = CAM_PIN_RESET;
  cfg.xclk_freq_hz = 20000000;
  cfg.pixel_format = PIXFORMAT_JPEG;
  cfg.frame_size = FRAMESIZE_SVGA;    // tampon en buyuk boyuta gore ayrilir (SVGA'ya kadar)
  cfg.jpeg_quality = 12;
  cfg.fb_count = 2;
  cfg.fb_location = CAMERA_FB_IN_PSRAM;
  cfg.grab_mode = CAMERA_GRAB_LATEST; // her zaman en taze kare

  esp_err_t err = esp_camera_init(&cfg);
  if (err != ESP_OK) {
    Serial.printf("[CAM] Baslatilamadi: 0x%x\n", err);
    return false;
  }
  sensor_t *s = esp_camera_sensor_get();
  s->set_framesize(s, FRAMESIZE_VGA);  // varsayilan: 640x480, BLE icin iyi denge
  Serial.printf("[CAM] Sensor PID: 0x%x %s\n", s->id.PID, s->id.PID == OV5640_PID ? "(OV5640)" : "");
  // Goruntu ters ise asagidaki satirlari ac:
  // s->set_vflip(s, 1);
  // s->set_hmirror(s, 1);
  return true;
}

static void doCapture() {
  if (!cameraOk) { sendPacket(P_IMG_ERROR, nullptr, 0); return; }
  sensor_t *s = esp_camera_sensor_get();
  framesize_t fs = captureFrameSize ? (framesize_t)captureFrameSize : FRAMESIZE_VGA;
  if (fs > FRAMESIZE_SVGA) fs = FRAMESIZE_SVGA;
  if (s->status.framesize != fs) {
    s->set_framesize(s, fs);
    delay(150);
  }
  camera_fb_t *fb = esp_camera_fb_get();      // ilk kare eski olabilir, at
  if (fb) esp_camera_fb_return(fb);
  fb = esp_camera_fb_get();
  if (!fb) { sendPacket(P_IMG_ERROR, nullptr, 0); return; }
  uint8_t hdr[4];
  put32(hdr, fb->len);
  digitalWrite(PIN_LED, LOW);
  uint32_t t0 = millis();
  sendPacket(P_IMG_START, hdr, 4);
  sendPacket(P_IMG_DATA, fb->buf, fb->len);
  sendPacket(P_IMG_END, nullptr, 0);
  Serial.printf("[CAM] %u bayt %lu ms'de gonderildi\n", fb->len, millis() - t0);
  esp_camera_fb_return(fb);
  digitalWrite(PIN_LED, HIGH);
}

// ------------------------------------------------------------------ Ses
static void setupAudio() {
  i2sMic.setPinsPdmRx(PIN_PDM_CLK, PIN_PDM_DATA);
  if (!i2sMic.begin(I2S_MODE_PDM_RX, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO)) {
    Serial.println("[MIC] PDM baslatilamadi!");
  }
  i2sSpk.setPins(PIN_I2S_BCLK, PIN_I2S_LRC, PIN_I2S_DIN);
  // Stereo: ayni ornegi iki kanala da yaziyoruz -> MAX98357A (L+R)/2 tam seviye calar
  if (!i2sSpk.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO)) {
    Serial.println("[SPK] I2S baslatilamadi!");
  }
}

static void writeSilence(uint32_t ms) {
  static int16_t zeros[256 * 2] = {0};
  uint32_t frames = playSampleRate * ms / 1000;
  while (frames) {
    uint32_t n = frames > 256 ? 256 : frames;
    i2sSpk.write((uint8_t *)zeros, n * 4);
    frames -= n;
  }
}

// Oynatma gorevi: PSRAM tamponundaki ADPCM'i cozer ve hoparlore yazar
static void playbackTask(void *) {
  static int16_t stereo[1024];
  uint32_t mySession = 0;
  size_t rd = 0;
  bool active = false, started = false;
  AdpcmState dec;
  for (;;) {
    uint32_t sess = playSession;
    if (sess != mySession) {
      mySession = sess;
      rd = 0;
      dec.reset();
      active = true;
      started = false;
      if (playSampleRate != SAMPLE_RATE) {
        i2sSpk.configureTX(playSampleRate, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
      }
    }
    if (!active) { vTaskDelay(pdMS_TO_TICKS(10)); continue; }

    if (playAbort) {
      playAbort = false;
      active = false;
      writeSilence(60);
      isPlaying = false;
      playDonePending = true;
      continue;
    }

    size_t wr = playWrite;
    bool ended = playEnded;
    if (wr < rd) { vTaskDelay(1); continue; }  // yeni oturum baslatiliyor
    size_t avail = wr - rd;

    if (!started) {
      if (avail >= PLAY_PREBUFFER || ended) started = true;
      else { vTaskDelay(pdMS_TO_TICKS(5)); continue; }
    }

    if (avail == 0) {
      if (ended) {
        writeSilence(120);
        active = false;
        isPlaying = false;
        playDonePending = true;
      } else {
        writeSilence(10);  // veri gecikti
      }
      continue;
    }

    size_t n = avail > 256 ? 256 : avail;
    int vol = volumePct;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
      uint8_t b = playBuf[rd + i];
      int16_t s1 = adpcmDecodeNibble(dec, b & 0x0F);
      int16_t s2 = adpcmDecodeNibble(dec, b >> 4);
      s1 = (int32_t)s1 * vol / 100;
      s2 = (int32_t)s2 * vol / 100;
      stereo[o++] = s1; stereo[o++] = s1;
      stereo[o++] = s2; stereo[o++] = s2;
    }
    rd += n;
    i2sSpk.write((uint8_t *)stereo, o * sizeof(int16_t));
  }
}

static void startMic(uint8_t source) {
  micStreaming = true;
  micSource = source;
  micStartMs = millis();
  micEnc.reset();
  hpPrevIn = hpPrevOut = 0;
  sendPacket(P_AUDIO_START, &source, 1);
  digitalWrite(PIN_LED, LOW);
  Serial.printf("[MIC] Kayit basladi (%s)\n", source ? "PC" : "dugme");
}

static void stopMic() {
  micStreaming = false;
  sendPacket(P_AUDIO_END, nullptr, 0);
  digitalWrite(PIN_LED, HIGH);
  Serial.println("[MIC] Kayit bitti");
}

static void pumpMic() {
  static int16_t pcm[MIC_FRAME];
  static uint8_t enc[MIC_FRAME / 2];
  size_t got = i2sMic.readBytes((char *)pcm, sizeof(pcm));
  size_t n = got / 2;
  if (n < 2) return;
  if (isPlaying) return;  // yari cift yonlu: JARVIS konusurken kendi sesini duymasin
  for (size_t i = 0; i < n; i++) {
    // DC sapmasini at (yuksek geciren filtre) + kazanc
    float x = pcm[i];
    float y = x - hpPrevIn + 0.995f * hpPrevOut;
    hpPrevIn = x; hpPrevOut = y;
    int32_t v = (int32_t)(y * MIC_GAIN);
    if (v > 32767) v = 32767;
    if (v < -32768) v = -32768;
    pcm[i] = v;
  }
  size_t m = adpcmEncode(micEnc, pcm, n & ~1u, enc);
  sendPacket(P_AUDIO_DATA, enc, m);
}

// ------------------------------------------------------------------ Ana program
void setup() {
  Serial.begin(115200);
  pinMode(PIN_BUTTON, INPUT_PULLUP);
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, HIGH);
  delay(300);
  Serial.println("\n=== JARVIS ESP32S3 ===");

  if (!psramFound()) Serial.println("!! PSRAM yok: Arduino IDE > Tools > PSRAM > OPI PSRAM secin");
  playBuf = (uint8_t *)ps_malloc(PLAY_BUF_SIZE);
  if (!playBuf) Serial.println("!! Oynatma tamponu ayrilamadi");

  cameraOk = setupCamera();
  setupAudio();
  setupBle();
  xTaskCreatePinnedToCore(playbackTask, "play", 6144, nullptr, 5, nullptr, 1);
}

void loop() {
  // --- bekleyen bildirimler
  if (helloPending && bleSubscribed) {
    helloPending = false;
    uint8_t hello[4] = {1 /*surum*/, (uint8_t)cameraOk, (uint8_t)(playBuf != nullptr), volumePct};
    sendPacket(P_HELLO, hello, sizeof(hello));
  }
  if (playDonePending) {
    playDonePending = false;
    sendPacket(P_PLAY_DONE, nullptr, 0);
  }
  if (captureRequested) {
    captureRequested = false;
    doCapture();
  }

  // --- dugme (bas-konus). Konusurken basilirsa JARVIS'i susturur.
  static bool lastBtn = false;
  static uint32_t btnChangeMs = 0;
  bool btn = digitalRead(PIN_BUTTON) == LOW;
  if (btn != lastBtn && millis() - btnChangeMs > 30) {
    lastBtn = btn;
    btnChangeMs = millis();
    if (btn) {
      if (isPlaying) playAbort = true;
      if (micStreaming) stopMic();  // PC dinlemesi aciksa kapat, dugme kaydi baslasin
      startMic(0);
    } else if (micStreaming && micSource == 0) {
      stopMic();
    }
  }

  // --- PC'den gelen dinleme istegi
  if (pcMicRequest && !micStreaming && bleSubscribed) startMic(1);
  if (!pcMicRequest && micStreaming && micSource == 1) stopMic();

  if (micStreaming) {
    if (!bleSubscribed) {
      micStreaming = false;
      digitalWrite(PIN_LED, HIGH);
    } else if (micSource == 0 && millis() - micStartMs > MAX_BUTTON_REC_MS) {
      stopMic();
    } else {
      pumpMic();  // ~32 ms bloklar
    }
  } else {
    delay(5);
  }
}
