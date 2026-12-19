# J.A.R.V.I.S. — XIAO ESP32S3 Sense + Gemini

Masanızdaki küçük bir cihaz sizi dinler, kamerasıyla görür ve JARVIS sesiyle cevap verir.
"Beyin" bilgisayarda çalışır (Gemini API), cihaz ile bilgisayar **Bluetooth (BLE)** ile konuşur.

```
 ┌──────── XIAO ESP32S3 Sense ────────┐        BLE         ┌──────────── PC (jarvis.py) ────────────┐
 │ PDM mikrofon ──ADPCM──────────────────────────────────► │ ses ──► Gemini (anlama + cevap + araçlar)│
 │ OV5640 kamera ──JPEG──────────────────────────────────► │ foto ─┘          │                       │
 │ MAX98357A ◄──────────ADPCM── JARVIS sesi ◄──────────────│ ◄── TTS + JARVIS efekti ◄┘               │
 │ BOOT düğmesi = bas-konuş           │                    │ Arayüz, "Hey Jarvis", PC kontrolleri    │
 └────────────────────────────────────┘                    └─────────────────────────────────────────┘
```

> **Bluetooth hakkında önemli not:** ESP32-S3'te klasik Bluetooth yok, yalnızca **BLE** var.
> Bu yüzden kulaklık gibi A2DP ses bağlantısı kurulamaz. Proje kendi BLE protokolünü kullanır:
> ses 4:1 sıkıştırılır (IMA ADPCM, 16 kHz → 8 KB/sn), fotoğraf JPEG olarak parça parça gönderilir.
> **Windows'un Bluetooth ayarlarından eşleştirme yapmayın**; uygulama cihazı kendisi bulur ve bağlanır.

---

## 1. Kablolama

| XIAO ESP32S3 | MAX98357A |
|---|---|
| GPIO2 (D1) | BCLK |
| GPIO3 (D2) | LRC |
| GPIO4 (D3) | DIN |
| 5V | Vin |
| GND | GND |

- Hoparlörü (4–8 Ω, 3 W'a kadar) MAX98357A'nın `+` / `−` çıkışlarına bağlayın.
- MAX98357A'nın **SD** ve **GAIN** pinlerini boş bırakın (varsayılan: sol+sağ karışımı, 9 dB).
  Ses çok kısıksa GAIN → GND (12 dB), çok yüksekse GAIN → Vin (6 dB).
- Mikrofon Sense kartının üstünde dahili (GPIO41/42), ek kablo gerekmez.
- OV5640'ı Sense kartındaki kamera konnektörüne takın. OV5640 çalışırken ısınır; normaldir.
- Bas-konuş için kartın **BOOT** düğmesi kullanılır (ek düğme gerekmez).

## 2. ESP32 firmware'i (Arduino IDE)

1. Arduino IDE → **Boards Manager** → `esp32` (Espressif) 3.x kurulu olsun.
2. **Library Manager** → `NimBLE-Arduino` (2.x) kurun.
3. `firmware/jarvis_esp32/jarvis_esp32.ino` dosyasını açın.
4. Araçlar menüsü:
   - Board: **XIAO_ESP32S3**
   - **PSRAM: OPI PSRAM** ← zorunlu (kamera ve ses tamponu PSRAM'de)
   - Partition Scheme: varsayılan (3MB APP) yeterli
5. Yükleyin. Seri monitörde (115200) şunu görmelisiniz:
   ```
   [CAM] Sensor PID: 0x5640 (OV5640)
   [BLE] Reklam basladi: JARVIS-S3
   ```
   Görüntü ters gelirse `.ino` içindeki `set_vflip` / `set_hmirror` satırlarını açın.

LED: kayıt sırasında ve fotoğraf gönderilirken yanar.

## 3. PC uygulaması

Gereken: Windows 10/11, Bluetooth 4.2+ (bilgisayarınızda Bluetooth açık olmalı), Python 3.11+.

**En kolay yol:** `pc_app/baslat.bat` dosyasına çift tıklayın.
İlk çalıştırmada her şeyi kurar ve `.env` dosyasını Not Defteri'nde açar.
`GEMINI_API_KEY=` satırına anahtarınızı yazın (https://aistudio.google.com/apikey), kaydedin, tekrar çalıştırın.

Elle kurmak isterseniz:

```powershell
cd pc_app
py -m venv .venv
.venv\Scripts\pip install -r requirements.txt
copy .env.example .env
notepad .env
.venv\Scripts\python jarvis.py
```

ESP32 bağlı değilken uygulama **bilgisayarın mikrofonunu ve hoparlörünü** kullanır; donanım olmadan da deneyebilirsiniz.

## 4. Kullanım

| Nasıl | Ne olur |
|---|---|
| ESP32'deki **BOOT** düğmesini basılı tutup konuşun, bırakın | Kayıt Gemini'ye gider, JARVIS hoparlörden cevap verir |
| JARVIS konuşurken BOOT'a basın | Susar ve sizi dinlemeye başlar |
| Arayüzde **🎤 Dinle** | Konuşmanız bitince (sessizlik) otomatik gönderir |
| Yazı kutusu | Yazarak sorun, sesli cevap gelir |
| **📷 Ne görüyorsun?** | Kameradan fotoğraf çeker ve anlatır |
| "Hey Jarvis" kutusu | Sürekli dinler, "Hey Jarvis" deyince uyanır (aşağıya bakın) |

Örnek komutlar: *"Ne görüyorsun?"*, *"Elimde kaç parmak var?"*, *"YouTube'u aç"*,
*"İnternette hava durumunu ara"*, *"Müziği durdur"*, *"Sesini biraz kıs"*, *"Saat kaç?"*, *"Hesap makinesini aç"*.

JARVIS konuşmanın önceki kısmını hatırlar; sıfırlamak için **🧹 Hafızayı sil**.

## 5. JARVIS sesi

- Varsayılan: **Gemini TTS** (`GEMINI_TTS_VOICE=Charon`). Ton bir talimatla yönlendirilir:
  sakin, kibar, hafif esprili bir yapay zekâ uşağı. `.env` içindeki `GEMINI_TTS_STYLE` ile değiştirebilirsiniz.
  Diğer erkek sesler: `Orus`, `Iapetus`, `Algenib`, `Fenrir`.
- Gemini TTS hata verirse otomatik olarak **Edge** sesine (`tr-TR-AhmetNeural`, ücretsiz) geçer.
  Sadece Edge kullanmak için `TTS_ENGINE=edge`.
- Üstüne **JARVIS efekti** eklenir (metalik renk + hafif yankı + küçük hoparlöre uygun EQ).
  `JARVIS_FX=0` kapatır, `1` en güçlüsü. `ornek_jarvis_sesi.wav` Edge sesi + efektle üretilmiş bir örnektir.

## 6. "Hey Jarvis" (isteğe bağlı)

```powershell
pc_app\.venv\Scripts\pip install openwakeword
```

Sonra arayüzde kutuyu işaretleyin ya da `.env` içinde `WAKE_WORD=1` yapın. İlk açılışta küçük model dosyaları indirilir.
Bu modda ESP32 mikrofonu sürekli BLE ile akıtır, algılama tamamen bilgisayarda (çevrimdışı) yapılır.
Yanlış tetiklenirse `WAKE_THRESHOLD` değerini yükseltin (ör. 0.6).

## 7. Sorun giderme

| Sorun | Çözüm |
|---|---|
| "ESP32 aranıyor…" hiç bitmiyor | Bilgisayarın Bluetooth'u açık mı? ESP32'yi Windows ayarlarından eşleştirdiyseniz kaldırın. Kartı resetleyin. |
| `PSRAM yok` / kamera başlamıyor | Arduino IDE → PSRAM: **OPI PSRAM** seçili olmalı. Kamera kablosunu kontrol edin. |
| Hoparlörden ses yok | BCLK/LRC/DIN sırasını kontrol edin; Vin'e 5V gidiyor mu? Ses seviyesi kaydırıcısı 0 olmasın. |
| Hoparlör cızırtılı | MAX98357A'yı 5V'tan besleyin, GND ortak olsun; `JARVIS_FX` değerini düşürün. |
| JARVIS sizi duymuyor / "ses çok sessizdi" | `.ino` içindeki `MIC_GAIN` değerini 6–8 yapın. Mikrofon kartın üstündeki küçük delik; kapatmayın. |
| Cevap yavaş | `GEMINI_THINKING_LEVEL=minimal`, `SHOW_TRANSCRIPT=0`, `TTS_ENGINE=edge` deneyin. |
| `Model not found` hatası | `GEMINI_MODEL` / `GEMINI_TTS_MODEL` değerlerini https://ai.google.dev/gemini-api/docs/models listesindeki bir modelle değiştirin. |

## Dosyalar

```
firmware/jarvis_esp32/   ESP32 kodu (mikrofon, kamera, hoparlör, BLE)
pc_app/jarvis.py         arayüz (çalıştırılacak dosya)
pc_app/core.py           dinle → düşün → konuş akışı
pc_app/brain.py          Gemini sohbeti, sistem talimatı ve araçlar
pc_app/voice.py          TTS (Gemini / Edge)
pc_app/audio.py          JARVIS efekti, konuşma algılama (VAD)
pc_app/ble_link.py       BLE protokolü
pc_app/pc_tools.py       site/uygulama açma, medya tuşları
```

### BLE protokolü (geliştirmek isterseniz)
Servis `a7c3e000-…`; `…e001` ESP→PC bildirim, `…e002` PC→ESP yazma. Her paketin ilk baytı tiptir:
`0x01/02/03` mikrofon başla/veri/bitti, `0x10/11/12/13` fotoğraf, `0x21` çalma bitti, `0x22` merhaba;
`0x81/82/83/84` çal başla/veri/bitti/dur, `0x90` fotoğraf çek, `0x91/92` mikrofon aç/kapat, `0xA1` ses seviyesi.
