/*
  NABIZ OLCER
  ESP32-C3 (SuperMini) + HW-487 nabiz sensoru + 1.69" ST7789V3 ekran (240x280)

  Ekranda: buyuk BPM sayisi, her atista yanip sonen kalp, kayan nabiz dalgasi
  ve durum yazisi. Seri Cizici (Serial Plotter) ile sinyali de izleyebilirsin.

  Gereken kutuphaneler (Kutuphane Yoneticisi'nden):
    - Adafruit GFX Library
    - Adafruit ST7735 and ST7789 Library
*/

#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>

// ------------------------------------------------------------------
// PINLER
// ------------------------------------------------------------------
#define PIN_TFT_SCL   4    // ekran SCL  (SPI saat)
#define PIN_TFT_SDA   6    // ekran SDA  (SPI veri / MOSI)
#define PIN_TFT_CS    7    // ekran CS
#define PIN_TFT_DC    10   // ekran DC
#define PIN_TFT_RST   1    // ekran RES
#define PIN_SENSOR    0    // HW-487 "S" ucu (ADC1_CH0)
#define PIN_LED       8    // kart uzerindeki mavi LED (LOW = yanar)

// ------------------------------------------------------------------
// AYARLAR
// ------------------------------------------------------------------
#define SERIAL_PLOT   1         // 1: Seri Cizici'ye sinyal gonder, 0: kapali

const uint32_t SAMPLE_MS     = 10;    // 100 Hz ornekleme
const uint32_t MIN_IBI_MS    = 300;   // 200 BPM ustunu kabul etme
const uint32_t MAX_IBI_MS    = 2000;  // 30 BPM altini kabul etme
const uint32_t NO_BEAT_MS    = 3000;  // bu sure atis yoksa "parmak yok"
const float    MIN_AMPLITUDE = 40.0f; // ADC birimi; bunun alti gurultu sayilir
const int      IBI_COUNT     = 8;     // BPM ortalamasi icin son 8 atis

// ------------------------------------------------------------------
// EKRAN DUZENI (dikey, 240 x 280)
// ------------------------------------------------------------------
const int SCREEN_W = 240;
const int SCREEN_H = 280;

const int HEART_X = 46;    // kalbin merkezi
const int HEART_Y = 88;

const int BPM_X = 96;      // BPM sayisinin sol ustu (yazi boyu 6 -> 36x48 / karakter)
const int BPM_Y = 66;

const int WAVE_Y = 150;    // dalga alani
const int WAVE_H = 92;

const int STATUS_Y = 254;  // durum yazisi

// Renkler (RGB565)
#define C_BG       ST77XX_BLACK
#define C_TEXT     ST77XX_WHITE
#define C_DIM      0x7BEF   // gri
#define C_LINE     0x2104   // koyu gri cizgi
#define C_WAVE     0x07E6   // yesil
#define C_HEART    0xF800   // kirmizi
#define C_HEART_DIM 0x7800  // koyu kirmizi
#define C_WARN     0xFFE0   // sari

// Adafruit GFX yazi tipindeki (CP437) Turkce harfler
//   Ö = \x99   Ç = \x80   Ü = \x9A
#define TXT_TITLE     "NABIZ " "\x99" "L" "\x80" "ER"            // NABIZ ÖLÇER
#define TXT_NOFINGER  "PARMAK BEKLENIYOR"
#define TXT_MEASURING "\x99" "L" "\x80" "\x9A" "L" "\x9A" "YOR..." // ÖLÇÜLÜYOR...
#define TXT_OK        "SINYAL IYI"
#define TXT_NOISY     "KIPIRDAMA"

Adafruit_ST7789 tft(PIN_TFT_CS, PIN_TFT_DC, PIN_TFT_RST);

// ------------------------------------------------------------------
// SINYAL ISLEME DURUMU
// ------------------------------------------------------------------
bool     filterReady = false;
float    smoothVal   = 0;     // gurultusu suzulmus sinyal
float    baseline    = 0;     // yavas degisen taban (DC)
float    envelope    = 0;     // tepe zarfi (otomatik esik icin)
float    waveScale   = 100;   // dalga cizimi icin olcek
bool     aboveThresh = false;

uint32_t lastBeatMs  = 0;
uint32_t ibiBuf[IBI_COUNT];
int      ibiLen      = 0;
int      ibiPos      = 0;
int      rejectCount = 0;
int      bpm         = 0;

enum State { ST_NOFINGER, ST_MEASURING, ST_OK, ST_NOISY };
State state = ST_NOFINGER;

// Ekran durumu (sadece degisince cizmek icin)
int      shownBpm     = -1;
State    shownState   = (State)-1;
bool     heartBig     = false;
uint32_t heartOnMs    = 0;
int      waveX        = 0;
int      waveLastY    = WAVE_Y + WAVE_H / 2;

uint32_t nextSampleMs = 0;

// ------------------------------------------------------------------
// YARDIMCI: CIZIM
// ------------------------------------------------------------------
void drawHeart(int cx, int cy, int r, uint16_t c) {
  tft.fillCircle(cx - r, cy, r, c);
  tft.fillCircle(cx + r, cy, r, c);
  tft.fillTriangle(cx - r, cy, cx + r, cy, cx, cy + r, c);            // ortadaki bosluk
  int side = (r * 28) / 16;                                           // ~1.75r
  tft.fillTriangle(cx - side, cy + r / 2, cx + side, cy + r / 2,
                   cx, cy + 2 * r + r / 2, c);                        // alt uc
}

void showHeart(bool big) {
  tft.fillRect(HEART_X - 36, HEART_Y - 20, 72, 64, C_BG);
  if (big) drawHeart(HEART_X, HEART_Y, 16, C_HEART);
  else     drawHeart(HEART_X, HEART_Y, 13, C_HEART_DIM);
  heartBig = big;
}

void printCentered(const char *s, int y, int size, uint16_t color) {
  int w = strlen(s) * 6 * size;
  tft.setTextSize(size);
  tft.setTextColor(color, C_BG);
  tft.setCursor((SCREEN_W - w) / 2, y);
  tft.print(s);
}

void showBpm(int value) {
  char buf[4];
  if (value > 0) snprintf(buf, sizeof(buf), "%3d", value);
  else           strcpy(buf, " --");
  tft.setTextSize(6);
  tft.setTextColor(value > 0 ? C_TEXT : C_DIM, C_BG);  // arka planli yazi: titreme yok
  tft.setCursor(BPM_X, BPM_Y);
  tft.print(buf);
  shownBpm = value;
}

void showStatus(State s) {
  tft.fillRect(0, STATUS_Y, SCREEN_W, 18, C_BG);
  switch (s) {
    case ST_NOFINGER:  printCentered(TXT_NOFINGER,  STATUS_Y, 2, C_DIM);  break;
    case ST_MEASURING: printCentered(TXT_MEASURING, STATUS_Y, 2, C_WARN); break;
    case ST_OK:        printCentered(TXT_OK,        STATUS_Y, 2, C_WAVE); break;
    case ST_NOISY:     printCentered(TXT_NOISY,     STATUS_Y, 2, C_WARN); break;
  }
  shownState = s;
}

void drawStaticScreen() {
  tft.fillScreen(C_BG);
  printCentered(TXT_TITLE, 12, 2, C_DIM);
  tft.drawFastHLine(20, 38, SCREEN_W - 40, C_LINE);

  tft.setTextSize(2);
  tft.setTextColor(C_DIM, C_BG);
  tft.setCursor(BPM_X + 3 * 36 - 36, BPM_Y + 54);   // "BPM" sayinin altinda, sagda
  tft.print("BPM");

  tft.drawFastHLine(0, WAVE_Y - 2, SCREEN_W, C_LINE);
  tft.drawFastHLine(0, WAVE_Y + WAVE_H + 1, SCREEN_W, C_LINE);

  showHeart(false);
  showBpm(0);
  showStatus(ST_NOFINGER);
}

// Dalgayi soldan saga "EKG monitoru" gibi tarar
void drawWavePoint(float sig) {
  float target = max(envelope, MIN_AMPLITUDE);
  waveScale += 0.05f * (target - waveScale);

  int yc = WAVE_Y + WAVE_H / 2;
  int y  = yc - (int)(sig / waveScale * (WAVE_H * 0.42f));
  y = constrain(y, WAVE_Y + 1, WAVE_Y + WAVE_H - 2);

  // ileriyi sil (tarama boslugu)
  tft.drawFastVLine((waveX + 4) % SCREEN_W, WAVE_Y, WAVE_H, C_BG);

  if (waveX == 0) tft.drawPixel(0, y, C_WAVE);
  else            tft.drawLine(waveX - 1, waveLastY, waveX, y, C_WAVE);

  waveLastY = y;
  waveX = (waveX + 1) % SCREEN_W;
}

// ------------------------------------------------------------------
// YARDIMCI: NABIZ HESABI
// ------------------------------------------------------------------
void resetBeats() {
  ibiLen = 0;
  ibiPos = 0;
  rejectCount = 0;
  bpm = 0;
}

float averageIbi() {
  if (ibiLen == 0) return 0;
  uint32_t sum = 0;
  for (int i = 0; i < ibiLen; i++) sum += ibiBuf[i];
  return (float)sum / ibiLen;
}

void addIbi(uint32_t ibi) {
  ibiBuf[ibiPos] = ibi;
  ibiPos = (ibiPos + 1) % IBI_COUNT;
  if (ibiLen < IBI_COUNT) ibiLen++;
}

void onBeat(uint32_t now) {
  uint32_t ibi = now - lastBeatMs;
  bool firstBeat = (lastBeatMs == 0) || (ibi > MAX_IBI_MS);
  lastBeatMs = now;

  // Ekran ve LED: her atista kalp yanip soner
  showHeart(true);
  heartOnMs = millis();
  digitalWrite(PIN_LED, LOW);

  if (firstBeat || ibi < MIN_IBI_MS) return;

  // Olcumun basinda: art arda iki atis birbirine benzemiyorsa bastan topla
  if (ibiLen > 0 && ibiLen < 3) {
    uint32_t prev = ibiBuf[(ibiPos + IBI_COUNT - 1) % IBI_COUNT];
    if (fabsf((float)ibi - prev) > 0.35f * prev) {
      resetBeats();
      addIbi(ibi);
      return;
    }
  }

  // Ortalamadan cok farkli atislar (hareket, parmak kaymasi) elenir
  float avg = averageIbi();
  if (ibiLen >= 3 && fabsf((float)ibi - avg) > 0.35f * avg) {
    if (++rejectCount >= 3) resetBeats();   // ritim gercekten degisti: bastan basla
    return;
  }
  rejectCount = 0;
  addIbi(ibi);

  if (ibiLen >= 3) bpm = (int)(60000.0f / averageIbi() + 0.5f);
}

// Bir ornek isler; t = ornegin zamani (ms)
void processSample(int raw, uint32_t t) {
  if (!filterReady) {
    smoothVal = baseline = raw;
    filterReady = true;
  }

  smoothVal += 0.35f * (raw - smoothVal);       // yuksek frekans gurultusunu suz
  baseline  += 0.01f * (smoothVal - baseline);  // ~1 sn'lik taban takibi
  float sig = smoothVal - baseline;             // sadece nabiz dalgasi kalir

  // Tepe zarfi: yeni tepe gelince yukselir, yavasca soner
  if (sig > envelope) envelope = sig;
  else                envelope *= 0.995f;

  float thresh = envelope * 0.5f;
  float avg = averageIbi();
  uint32_t refractory = MIN_IBI_MS;
  if (ibiLen >= 3) refractory = max(MIN_IBI_MS, (uint32_t)(avg * 0.6f));

  // Esigi yukari dogru gecis = atis
  if (!aboveThresh && sig > thresh && envelope > MIN_AMPLITUDE) {
    aboveThresh = true;
    if (lastBeatMs == 0 || t - lastBeatMs > refractory) onBeat(t);
  } else if (aboveThresh && sig < thresh * 0.4f) {
    aboveThresh = false;
  }

  // Durumu belirle
  bool saturated = (raw < 30 || raw > 4065);
  bool beatsRecent = (lastBeatMs != 0) && (t - lastBeatMs < NO_BEAT_MS);
  if (saturated || !beatsRecent || envelope < MIN_AMPLITUDE) {
    if (state != ST_NOFINGER) resetBeats();
    state = ST_NOFINGER;
  } else if (rejectCount > 0) {
    state = ST_NOISY;
  } else if (bpm == 0) {
    state = ST_MEASURING;
  } else {
    state = ST_OK;
  }

  drawWavePoint(sig);

#if SERIAL_PLOT
  Serial.printf("ham:%d,sinyal:%.0f,esik:%.0f,bpm:%d\n",
                raw - 2048, sig, thresh, bpm);
#endif
}

int readSensor() {
  // 4 okumanin ortalamasi: ESP32-C3 ADC'si gurultuludur
  int sum = 0;
  for (int i = 0; i < 4; i++) sum += analogRead(PIN_SENSOR);
  return sum / 4;
}

// ------------------------------------------------------------------
void setup() {
  Serial.begin(115200);

  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, HIGH);   // LED kapali

  analogReadResolution(12);      // 0..4095
  analogSetAttenuation(ADC_11db);

  // ESP32-C3'te SPI pinlerini kendimiz veriyoruz (MISO kullanilmiyor)
  SPI.begin(PIN_TFT_SCL, -1, PIN_TFT_SDA, -1);
  tft.init(240, 280);            // 1.69" ST7789V3
  tft.setSPISpeed(40000000);
  tft.setRotation(0);            // dikey; ters gorunurse 2 yap
  tft.cp437(true);               // Ö, Ç, Ü harfleri icin

  drawStaticScreen();
  nextSampleMs = millis();
}

void loop() {
  uint32_t now = millis();

  // Sabit aralikla ornek al (cizim gecikirse aradaki ornekler telafi edilir)
  while ((int32_t)(now - nextSampleMs) >= 0) {
    processSample(readSensor(), nextSampleMs);
    nextSampleMs += SAMPLE_MS;
  }

  // Kalp ve LED atistan 150 ms sonra soner
  if (heartBig && millis() - heartOnMs > 150) {
    showHeart(false);
    digitalWrite(PIN_LED, HIGH);
  }

  // Yazilar sadece degisince yeniden cizilir
  if (bpm != shownBpm)     showBpm(bpm);
  if (state != shownState) showStatus(state);
}