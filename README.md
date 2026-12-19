# J.A.R.V.I.S. — tamamen XIAO ESP32S3 Sense üzerinde

Bilgisayar gerekmez. Kart Wi‑Fi ile doğrudan Google Gemini'ye bağlanır, seni dinler,
kamerasıyla bakar ve JARVIS sesiyle MAX98357A hoparlöründen cevap verir.

```
 BOOT'a bas, konuş, bırak
        │
        ▼
 PDM mikrofon ─► WAV ─► Gemini (anlar, gerekirse Google'da arar)
                              │
                 "foto" derse ├─► OV5640 fotoğraf çeker ─► Gemini fotoğrafa bakıp cevaplar
                              ▼
                     Fish Audio sesi (hep aynı ses; yedek: ElevenLabs → Cartesia)
                              ▼
                 JARVIS efekti (metalik renk + yankı) ─► MAX98357A ─► hoparlör
```

## 1. Kablolama

| XIAO ESP32S3 | MAX98357A |
|---|---|
| GPIO2 (D1) | BCLK |
| GPIO3 (D2) | LRC |
| GPIO4 (D3) | DIN |
| 5V | Vin |
| GND | GND |

- Hoparlör (4–8 Ω) MAX98357A'nın `+` / `−` uçlarına bağlanır. **SD** ve **GAIN** boş kalabilir.
  Ses kısıksa GAIN → GND (12 dB), çok yüksekse GAIN → Vin (6 dB).
- Mikrofon kartın üstünde dahilidir. OV5640 kamera konnektörüne takılır (çalışırken ısınması normal).
- Bas‑konuş için kartın **BOOT** düğmesi kullanılır. LED kayıt ve düşünme sırasında yanar.
- Kartı 5V/1A'lik iyi bir USB adaptörden besleyin; Wi‑Fi + hoparlör anlık akım çeker.

## 2. Ayarlar — `jarvis_esp32/secrets.h` ve `config.h`

Gizli bilgiler (Wi-Fi, tüm API anahtarları, Cloudflare Account ID, bilgisayar eşleşme anahtarı)
**tek bir dosyada** durur: `jarvis_esp32/secrets.h`. Bu dosya `.gitignore`'da olduğu için GitHub'a gitmez.
Hem kart hem de `jarvis_pc` uygulaması bilgilerini buradan okur.

İlk kurulumda `jarvis_esp32/secrets.example.h` dosyasını `secrets.h` adıyla kopyalayın. Zorunlu olanlar:

```c
#define WIFI_SSID      "WIFI_ADINIZ"        // 2.4 GHz ağ olmalı
#define WIFI_PASSWORD  "WIFI_SIFRENIZ"
#define GEMINI_API_KEY "BURAYA_API_ANAHTARINIZ"   // https://aistudio.google.com/apikey
```

`PC_TOKEN` için rastgele uzun bir metin yazın (bilgisayar bağlantısı için). Diğer ayarlar gizli değildir ve
`config.h` içindedir. İsteğe bağlı: efekt gücü (`JARVIS_FX`), mikrofon kazancı (`MIC_GAIN`), Google araması (`USE_GOOGLE_SEARCH`),
kamera çözünürlüğü, hitap şekli (`USER_TITLE`).

### Yedek yapay zekalar (isteğe bağlı; hepsi ücretsiz, kart istemez)

Gemini'nin günlük kotası dolunca JARVIS **sırayla** bir sonraki servise geçer. Anahtarı boş olan servis
atlanır. Limiti dolan servis (HTTP 429) 15 dakika, anahtarı hatalı olan (401/403) 6 saat atlanır,
sonra yeniden denenir. Anahtarları `secrets.h`'e yazın (modeller `config.h`'deki "YEDEK SERVISLER" bölümünde).

| Sıra | Sohbet + görüntü | Ücretsiz limit | Anahtar |
|---|---|---|---|
| 1 | Gemini | model başına günlük | aistudio.google.com/apikey |
| 2 | Groq — `qwen/qwen3.8-27b` | 1000 istek/gün | console.groq.com/keys → `GROQ_API_KEY` |
| 3 | Cloudflare Workers AI — `@cf/qwen/qwen3.8-27b` | 10.000 neuron/gün | dash.cloudflare.com → AI → Workers AI → *Use REST API* → `CF_ACCOUNT_ID` + `CF_API_TOKEN` |
| 4 | OpenRouter — `google/gemma-4-31b-it:free` | 50 istek/gün | openrouter.ai/keys → `OPENROUTER_API_KEY` |

Yedek sohbet modelleri sesi doğrudan dinleyemez; kayıt önce Whisper ile yazıya dökülür
(Groq → Cloudflare, hangisinin anahtarı varsa). Groq anahtarı tek başına hem yazıya dökmeyi
hem sohbeti karşılar; **en çok önerilen ilk yedek budur.**

Ses hep aynı kalsın diye her zaman Fish Audio konuşur; ElevenLabs ve Cartesia yalnızca Fish cevap vermezse devreye girer. Gemini TTS
kaldırıldı: günlük kotası ~10 istekti ve dolunca her cevapta beklemeye yol açıyordu.
Anahtarı boş olan servis atlanır. Anahtarları `secrets.h`'e yazın.

| Sıra | Ses (Türkçe erkek sesi) | İlk ses | Ücretsiz limit | Anahtar |
|---|---|---|---|---|
| 1 | Fish Audio — `s3-pro-free`, "Türkçe Erkek Ses" | ~1,8 sn (ölçülen, TLS dahil) | ücretsiz geliştirici modeli, sabit sınır yok (dönem sonu duyurulacak) | fish.audio → Developers → API Keys → `#define FISH_API_KEY "..."` |
| 2 | ElevenLabs — `eleven_flash_v2_5`, Daniel sesi | ~1,6 sn (ölçülen, TLS dahil) | 10.000 kredi/ay (~20 dk ses), **kart istemez** | elevenlabs.io → kayıt → profil → **API Keys** → *Create API Key* → `ELEVEN_API_KEY` |
| 3 | Cartesia — `sonic-3.6`, "Taylan" sesi | ~40–90 ms | 20.000 kredi/ay (~27 dk ses), kişisel kullanım | play.cartesia.ai/keys → `#define CARTESIA_API_KEY "sk_car_..."` |

Sesi değiştirmek için `config.h`'e `CARTESIA_VOICE_ID` ya da `FISH_VOICE_ID` ekleyin
(Cartesia ses kütüphanesi ya da fish.audio'daki ses sayfasının adresindeki kimlik).
Log'daki `[YEDEK] <servis> -> ilk ses XXX ms` satırı gerçek gecikmeyi gösterir.

### İnternet araması (fiyat, haber, hava, kur, skor)

Groq anahtarı girildiyse JARVIS internette arama yapabilir. Cevabı hangi model veriyorsa (Gemini ya da
bir yedek) güncel bilgi gerektiğinde `ara:<sorgu>` eylemini seçer. JARVIS sorguyu Groq'un
`openai/gpt-oss-120b` modeline, yerleşik `browser_search` aracıyla gönderir. Sunucu internette arar ve
kısa, sesli okunacak bir özet döndürür. Bu ~3–4 sn sürer. Seri Monitör'de `[ARAMA] ...` satırı görünür.

- Ek anahtar gerekmez; Groq'un ücretsiz günlük sınırı geçerlidir. `/durum` listesinde 10. servis "Groq arama"dır.
- Model `jarvis_esp32.ino`'da `GROQ_SEARCH_MODEL` ile değişir (`openai/gpt-oss-20b` daha hızlı ama daha zayıf).
  İsterseniz `config.h`'e `#define GROQ_SEARCH_MODEL "..."` ekleyerek de değiştirebilirsiniz.
- Belirli bir sitedeki anlık fiyatlar (ör. tek bir mağazanın en ucuz satıcısı) her zaman güvenilir değildir.

Bilerek eklenmeyenler: ücretli ya da kart isteyen servisler (GPT, Google Cloud TTS, Azure); GitHub Models (Temmuz 2026'da kapatıldı); Groq ve Cloudflare'in ses servisleri
(Türkçe sesleri yok). `/durum` her servisin "hazır / molada / anahtar yok" durumunu gösterir.

> API anahtarları firmware'in içine gömülür. Kodu paylaşırken `secrets.h`'yi paylaşmayın (GitHub'a zaten gitmez).

## 3. Yükleme (Arduino IDE)

1. Boards Manager → **esp32** (Espressif) 3.x
2. Library Manager → **ArduinoJson** 7.x
3. `jarvis_esp32/jarvis_esp32.ino` dosyasını açın
4. Tools: Board **XIAO_ESP32S3**, **PSRAM: OPI PSRAM** (zorunlu). Bölüm tablosu klasördeki
   `partitions.csv` dosyasından gelir (3.5 MB program + 4.4 MB ses modeli).
5. **"Jarvis" ses modeli — bir kez:** `srmodels_jarvis.bin` flash'ın `0x390000` adresine yüklenir
   (Seri Monitör kapalıyken; normal yüklemeler bu bölüme dokunmaz):

   ```
   esptool --chip esp32s3 --port COM5 write-flash 0x390000 jarvis_esp32/srmodels_jarvis.bin
   ```
   (esptool: `%LOCALAPPDATA%\Arduino15\packages\esp32\tools\esptool_py\<sürüm>\esptool.exe`)
6. Yükleyin ve Seri Monitör'ü 115200'de açın:

```
=== J.A.R.V.I.S. (bagimsiz ESP32 surumu) ===
[KAMERA] PID 0x5640 (OV5640)
[WIFI] ... tamam, IP 192.168.1.42
[UYANDIRMA] model: wn9_jarvis_tts
[UYANDIRMA] "Jarvis" dinleniyor
```
Açılışta kısa bir "hazır" melodisi çalar (`BOOT_GREETING 1` ile sesli selam).

## 4. Kullanım

| Nasıl | Ne olur |
|---|---|
| **"Jarvis"** de → bip → konuş → sus | Sustuktan ~1 sn sonra kayıt biter, JARVIS cevap verir ("Hey Jarvis" de olur) |
| **BOOT**'u basılı tut → konuş → bırak | Bip sesleri kaydın başını/sonunu belirtir, ardından JARVIS cevap verir |
| JARVIS konuşurken **BOOT**'a bas | Susar, seni dinlemeye başlar |
| Seri Monitör'e yaz | Yazılı soru; cevap yine hoparlörden gelir |

Örnekler: *"Ne görüyorsun?"*, *"Elimde kaç parmak var?"*, *"İstanbul'da yarın hava nasıl?"*,
*"Dolar kaç lira?"*, *"Saat kaç?"*, *"Sesini biraz kıs"*, *"Bana bir fıkra anlat"*.

JARVIS son 4 konuşmayı hatırlar (`HISTORY_TURNS`). Ses seviyesi kalıcıdır (yeniden başlatınca korunur).

Seri komutlar: `/yardim`, `/sifirla` (hafızayı sil), `/foto`, `/ses 60`, `/test` (hoparlör), `/mic` ("Jarvis" algılama testi), `/durum` (servisler numaralı), `/atla N` (N numaralı servisi 15 dk atla — yedekleri denemek için), `/hazirla` (atlanan servisleri geri aç), `/wifi` (Bluetooth Wi-Fi kurulum modu). İnternet araması için normal soru sorun ("Bugün gram altın kaç TL?").

### Telefon uygulaması: JARVIS Kontrol (Android)

`jarvis_android/JARVIS-Kontrol.apk` dosyasını telefona kopyalayıp açın ("bilinmeyen kaynaklardan
yükleme" izni istenebilir). Uygulamanın iki sekmesi vardır:

**Wi-Fi Kurulum (Bluetooth):** Wi-Fi değiştiğinde kodu yeniden yüklemeye gerek kalmaz.
1. JARVIS kurulum moduna geçer. Bu, açılışta Wi-Fi'ye bağlanamazsa kendiliğinden olur; ya da
   uygulamada **Wi-Fi değiştir**'e dokunun veya Seri Monitör'e `/wifi` yazın. Kurulum modunda LED
   yavaşça yanıp söner ve iki bip çalar.
2. Uygulamada **JARVIS'i bul**'a dokunun (Bluetooth izni istenir). JARVIS'in gördüğü ağlar sinyal
   gücüyle listelenir.
3. Ağı seçin, şifreyi girin. JARVIS bağlanmayı dener: başarılıysa ağı hafızasına kaydeder ve yeniden
   başlar, uygulama da kendiliğinden **Canlı Log**'a geçer. Şifre yanlışsa "bağlanamadı" yazar.

Kaydedilen ağ `secrets.h`'deki `WIFI_SSID`/`WIFI_PASSWORD`'ün önüne geçer. Kurulum modunda 10 dakika
işlem yapılmazsa kart yeniden başlar. Seri Monitör'den `/iptal` yazarak da çıkabilirsiniz.
Bellek için Bluetooth yalnızca bu modda açılır.

**Canlı Log (Wi-Fi):** Seri Monitör'deki her şey Wi-Fi üzerinden canlı görünür; USB kablosu gerekmez.
- Uygulama kartın IP adresini kurulumdan sonra kendisi bilir. IP değişirse karta bağlanamadığında
  ağda `jarvis` adıyla arar; **Bul** düğmesi de aynı işi yapar.
- Hazır komut düğmeleri: Durum, Fotoğraf, Hoparlör testi, Servisleri aç, Hafızayı sil, Yardım,
  Ses seviyesi, Servis atla, Mikrofon testi, Wi-Fi değiştir, Logu temizle.
- Alttaki kutuya komut ya da JARVIS'e soru yazılabilir. Cevap kartın hoparlöründen gelir.
- Uygulama olmadan da çalışır: aynı ağdaki herhangi bir tarayıcıdan `http://<kartın IP'si>/` ya da
  `http://jarvis.local/` adresini açın.

Not: Ağdaki herkes bu sayfaya erişebilir ve komut gönderebilir; ev ağı için tasarlanmıştır.
Bluetooth kurulumu şifresiz bir bağlantıdır ve yalnızca kurulum modundaki birkaç dakika açıktır.

## 4b. Bilgisayar kontrolü — `jarvis_pc/`

JARVIS aynı Wi-Fi'daki bilgisayarınızda uygulama açabilir, kapatabilir, ses/medya kontrolü yapabilir, metin yazabilir, ekran görüntüsü alabilir.

**Başlatma:** `jarvis_pc/JARVIS_PC_baslat.bat` dosyasına çift tıklayın (ya da `py jarvis_pc.py`). Arayüz kendiliğinden açılır: http://127.0.0.1:8777. Kurulum gerekmez; yalnızca Python 3 kullanır.
İlk açılışta Windows Güvenlik Duvarı sorarsa **Özel ağlar** için izin verin. Yoksa kart bağlanamaz.

**Bağlantı:**
- **Keşif:** Bilgisayar 2 saniyede bir UDP 8771'e yayın yapar, kart onu otomatik bulur. Son bilinen IP kartın hafızasında tutulur.
- **Kanal:** Kart bilgisayara kalıcı bir **TCP 8770** bağlantısı açar. Mesajlar satır satır JSON'dur. Komut başına gecikme yaklaşık 25–100 ms; her 3 saniyede bir ping atılır.
- **Güvenlik:** Bağlantı `secrets.h` içindeki `PC_TOKEN` ile kabul edilir; `jarvis_pc` anahtarı aynı dosyadan okur. Arayüz yalnızca bu bilgisayardan açılabilir.

**Örnek komutlar:**
- "Jarvis, bilgisayarda Spotify'ı aç"
- "Chrome'u kapat"
- "YouTube'u aç"
- "bilgisayarın sesini 30 yap"
- "sonraki şarkı"
- "ekran görüntüsü al"
- "bilgisayarı kilitle"
- "şarj kaç?"

**Arayüz:**
- Bağlantı durumu, gecikme grafiği ve hızlı işlem düğmeleri.
- Konuşma akışı: JARVIS'e yazarak soru sorabilir ya da doğrudan komut çalıştırabilirsiniz (ör. `ac not defteri`).
- Canlı loglar: JARVIS ve bilgisayar logları ayrı ayrı süzülebilir. Loglar `jarvis_pc/loglar/` klasörüne de günlük dosya olarak kaydedilir.

**Onay gerektiren işlemler:**
- Bilgisayarı kapatma, yeniden başlatma ve uyku her zaman ekranda onay ister.
- Serbest PowerShell komutları varsayılan olarak **Onaylı** moddadır; arayüzden Kapalı / Onaylı / Açık arasında değiştirebilirsiniz.

Seri Monitörden test etmek için: `/pc` bağlantı durumunu gösterir, `/pc ac not defteri` doğrudan komut gönderir.

## 5. Bilmeniz gerekenler

- **Gecikme:** Siz konuşurken hem Gemini'ye hem Fish Audio'ya bağlantı önceden kurulur (iki ayrı TLS
  bağlantısı, tamponları PSRAM'de). Ölçülen: Gemini cevabı ~0,65 sn + Fish ilk ses ~0,5 sn, yani sorudan
  sese ~1,2 sn. Ses akış halinde gelir, ilk parça gelir gelmez çalar. 50 sn'den uzun sessizlikten sonraki
  ilk soruda bağlantı yeniden kurulur.
- **Uyandırma kelimesi:** "Jarvis" internetsiz, kartın içinde (Espressif ESP-SR WakeNet) algılanır;
  JARVIS konuşurken dinleme kapalıdır. Boşuna uyanırsa ve kimse konuşmazsa 5 sn sonra vazgeçer
  (API isteği atılmaz). `config.h`: `WAKE_WORD`, `WAKE_SILENCE_MS`, `WAKE_LISTEN_MS`, `WAKE_MIN_RMS`.
- **Ücretsiz kota:** Her modelin günlük sınırı ayrı. Bir model `HTTP 429` verirse JARVIS
  kendiliğinden sıradaki Gemini modeline, hepsi dolarsa yedek servislere geçer (2. bölüm).
  Hiçbir yedeğin anahtarı yoksa iki kısa hata biplemesi çalar.
- **Token tasarrufu:** Kısa sistem talimatı (~200 token), son 4 konuşma, cevap üst sınırı
  (`MAX_REPLY_TOKENS`), düşünme `minimal`, kaydın başındaki/sonundaki sessizlik kırpılır
  (ses saniye başı ~25 token), kamera fotoğrafı düşük ayrıntıda gider (~280 token; eskiden ~1100)
  ve fotoğraflı istekte geçmiş gönderilmez. Yazı okutacaksanız `CAMERA_DETAIL`'i `MEDIUM` yapın.

## 6. Sorun giderme

| Belirti | Çözüm |
|---|---|
| `[WIFI] ... BASARISIZ` | Kart kendiliğinden Bluetooth kurulum moduna geçer: uygulamadan ağı yeniden seçin. Ağ 2.4 GHz olmalı. |
| Uygulama "JARVIS bulunamadı" diyor | Kart kurulum modunda mı (LED yavaş yanıp sönüyor mu)? Telefonda Bluetooth açık mı? Android 11 ve öncesinde Konum da açık olmalı. |
| Canlı Log "Bağlantı yok" | Telefon kartla aynı Wi-Fi'de olmalı (mobil veri değil). **Bul**'a dokunun. |
| `[TLS] baglanti BASARISIZ` | Bellek yetmiyor olabilir: Seri Monitör'deki `[BELLEK]` satırına bakın. |
| `PSRAM YOK` | Tools → PSRAM → **OPI PSRAM** seçin. |
| `HTTP 400` / `API key not valid` | `GEMINI_API_KEY` yanlış. |
| `HTTP 404` / `Model not found` | `GEMINI_MODEL` değerini https://ai.google.dev/gemini-api/docs/models listesindeki bir modelle değiştirin. |
| `HTTP 429` | Kota doldu; yedek modellere geçilir. Hepsi doluysa ertesi gün sıfırlanır. |
| `[YEDEK] ... anahtar ya da yetki hatasi` | O servisin anahtarı yanlış (Cloudflare'de Account ID'yi de kontrol edin); 6 saat atlanır. |
| `[YEDEK] ... kota/limit doldu` | O servisin limiti doldu; 15 dk atlanıp sıradakine geçilir. |
| `ElevenLabs -> 401 ... missing the permission text_to_speech` | Anahtar kısıtlı oluşturulmuş: elevenlabs.io → API Keys → anahtarı düzenleyin → *Text to Speech* izni **Access** olsun. Sonra `/hazirla` yazın ya da kartı yeniden başlatın. |
| `ElevenLabs -> 401 ... quota_exceeded` | ElevenLabs'ın aylık ücretsiz kredisi bitti; ay başında yenilenir. |
| `[UYANDIRMA] ... ses modeli yok` | `srmodels_jarvis.bin`'i 0x390000'a yükleyin (Yükleme 5. adım). |
| "Jarvis" deyince uyanmıyor | `/mic` yazıp birkaç kez "Jarvis" deyin; "AFE hacim" konuşurken -25 dBFS civarı olmalı. Düşükse `WAKE_GAIN`i 16–20 yapın. |
| "Jarvis" demeden uyanıyor / kaydı erken kesiyor | `WAKE_GAIN`i 8 yapın, `WAKE_MIN_RMS`i artırın / `WAKE_SILENCE_MS`i 1200 yapın. |
| `[SES] veri N kez gecikti` | Wi-Fi zayıf (RSSI -80 altı): kartın anteninin takılı olduğundan emin olun, modeme yaklaştırın. |
| İki kısa hata biplemesi | Ağ ya da API hatası; ayrıntı Seri Monitör'de. |
| JARVIS sizi duymuyor / "tekrar eder misiniz" diyor | `MIC_GAIN` değerini 6–8 yapın; kartın üstündeki mikrofon deliğini kapatmayın. |
| Hoparlör sessiz | BCLK/LRC/DIN sırası, Vin'de 5V, `/ses 80` deneyin. |
| Ses cızırtılı/boğuk | `JARVIS_FX`'i düşürün (ör. 30), 5V beslemesini iyileştirin. |
| Görüntü ters | `jarvis_esp32.ino` içindeki `set_vflip` / `set_hmirror` satırlarını açın. |

## Dosyalar

```
jarvis_esp32/jarvis_esp32.ino   ana program (Wi-Fi, Gemini, ses servisleri, kamera, ses)
jarvis_esp32/config.h           AYARLAR (gizli olmayan)
jarvis_esp32/secrets.h          GİZLİ: Wi-Fi + anahtarlar (GitHub'a gitmez; örneği secrets.example.h)
jarvis_esp32/util.h             base64, JSON, PSRAM tamponu
jarvis_esp32/fx.h               JARVIS ses efekti (akış halinde)
jarvis_esp32/net.h              HTTPS yardımcıları (kalıcı bağlantı, akış okuma)
jarvis_esp32/logweb.h           Seri çıktının Wi-Fi'den izlenmesi (web sunucusu, /log /cmd /info)
jarvis_esp32/blesetup.h         Bluetooth ile Wi-Fi kurulumu
jarvis_android/                 JARVIS Kontrol Android uygulaması (Java); JARVIS-Kontrol.apk hazır derlenmiş
jarvis_esp32/partitions.csv     flash bölümleri (program + ses modeli)
jarvis_esp32/srmodels_jarvis.bin  "Jarvis" uyandırma modeli (Espressif ESP-SR, bir kez yüklenir)
eski_pc_surumu/                 önceki (PC + Bluetooth) sürüm, artık gerekmez
```
