// =====================================================================
//  JARVIS AYARLARI  —  gizli bilgiler secrets.h icinde, burada sadece ayarlar
// =====================================================================

// Anahtarlar, Wi-Fi ve hesap kimlikleri ayri dosyada: secrets.h (GitHub'a gitmez).
// Ilk kurulumda: secrets.example.h -> secrets.h olarak kopyalayip doldurun.
#if __has_include("secrets.h")
#include "secrets.h"
#else
#error "secrets.h yok: jarvis_esp32/secrets.example.h dosyasini secrets.h adiyla kopyalayip doldurun."
#endif
#pragma once

// ---- Wi-Fi (2.4 GHz ag olmali; ESP32 5 GHz'e baglanamaz)
//      WIFI_SSID  -> secrets.h
//      WIFI_PASSWORD  -> secrets.h

// ---- Gemini API anahtari: https://aistudio.google.com/apikey
//      GEMINI_API_KEY  -> secrets.h

// ---- Modeller
// gemini-3.5-flash-lite: hizli (~2 sn) ve ucretsiz katmanda calisiyor.
// ("gemini-flash-latest" bu anahtarda kota hatasi veriyor, "gemini-3.5-flash" ~40 sn suruyor)
#define GEMINI_MODEL    "gemini-3.5-flash-lite"
// Dusunme seviyesi: "minimal" | "low" | "medium" | "high" | "" (model varsayilani)
#define GEMINI_THINKING "minimal"
// Google aramasi (hava durumu, haberler icin). Ucretsiz katmanda kota YOK (HTTP 429) -> 0.
// Faturalandirma acik bir projede 1 yapabilirsiniz.
#define USE_GOOGLE_SEARCH 0

#define TTS_MODEL "gemini-3.8-flash-lite-tts"
// Erkek sesler: Charon (bilgilendirici), Orus (kararli), Iapetus (net), Algenib (bogukca), Fenrir
// Acilista sesli selam (1 TTS istegi harcar; ucretsiz kota gunde ~10/model). 0 = sadece bip.
#define BOOT_GREETING 0
#define TTS_VOICE "Charon"
// Ses tonu talimati. Bos kalsin: "lite" TTS modeli talimati da yuksek sesle okuyor.
#define TTS_STYLE ""

// =====================================================================
//  YEDEK SERVISLER — Gemini'nin kotasi dolunca SIRAYLA bunlara gecilir.
//  Anahtari bos olan servis atlanir. Limiti dolan (HTTP 429) servis 15 dk,
//  anahtari hatali olan (401/403) 6 saat atlanir; sonra yeniden denenir.
//  Sohbet+goruntu sirasi: Gemini -> Groq -> Cloudflare -> OpenRouter
//  Ses sirasi:            Gemini TTS -> ElevenLabs
//  (Yedek sohbet modelleri sesi dinleyemez: kayit once Groq/Cloudflare
//   Whisper ile yaziya dokulur.)
//  Hepsi ucretsiz ve kart istemez.
// =====================================================================

// ---- Groq (ucretsiz): https://console.groq.com/keys
// qwen: 1000 istek/gun, goruntu anlar. Whisper: 2000 istek/gun.
//      GROQ_API_KEY  -> secrets.h
#define GROQ_CHAT_MODEL "qwen/qwen3.8-27b"
#define GROQ_EFFORT     "none"                  // dusunme kapali (hizli, az token)
#define GROQ_STT_MODEL  "whisper-large-v3-turbo"

// ---- Cloudflare Workers AI (ucretsiz, gunde 10.000 "neuron"):
// https://dash.cloudflare.com -> AI -> Workers AI -> "Use REST API": Account ID + API token
//      CF_ACCOUNT_ID  -> secrets.h
//      CF_API_TOKEN  -> secrets.h
#define CF_CHAT_MODEL   "@cf/qwen/qwen3.8-27b"
#define CF_EFFORT       "low"

// ---- OpenRouter (ucretsiz modeller, gunde 50 istek): https://openrouter.ai/keys
//      OPENROUTER_API_KEY  -> secrets.h
#define OPENROUTER_MODEL   "google/gemma-4-31b-it:free"

// ---- ElevenLabs (ucretsiz, KART ISTEMEZ: ayda 10.000 kredi, Flash modelle ~20 dk ses)
// https://elevenlabs.io -> kayit -> sol alt profil -> API Keys -> Create API Key
//      ELEVEN_API_KEY  -> secrets.h
#define ELEVEN_MODEL    "eleven_flash_v2_5"     // hizli ve Turkce destekli; karakter basina yarim kredi
// Ses: Daniel (kalin, resmi Ingiliz erkek sesi). Baska ses icin Voices sayfasindan ID kopyalayin.
#define ELEVEN_VOICE_ID "onwK4e9ZLuTAKqWW03F9"

// Yaziya dokmede dil ("" = otomatik algila)
#define STT_LANGUAGE "tr"

// ---- Token tasarrufu
#define MAX_REPLY_TOKENS 400  // cevap ust siniri (uzun cevaplar hem sohbet hem ses kotasini yer)
#define HISTORY_TURNS 4       // hatirlanan son konusma sayisi (her istekte tekrar gonderilir)
// Kamera goruntusunun ayrintisi: MEDIA_RESOLUTION_LOW (~280 token) | _MEDIUM (~560) | _HIGH (~1120)
// Yazi okutacaksaniz MEDIUM yapin.
#define CAMERA_DETAIL "MEDIA_RESOLUTION_LOW"

// ---- Kisilik
#define USER_TITLE "efendim"

// ---- Ses
#define DEFAULT_VOLUME 70     // 0-100 (sesli komutla da degisir, hafizada kalir)
#define JARVIS_FX      60     // JARVIS efekti: 0 = kapali, 100 = guclu
#define MIC_GAIN       8      // kayit (Gemini) mikrofon kazanci; sizi az duyuyorsa 10-12 yapin
#define MAX_RECORD_SEC 15     // tek seferde en uzun kayit

// ---- Kamera cozunurlugu: FRAMESIZE_QVGA (320x240) | FRAMESIZE_VGA (640x480) | FRAMESIZE_SVGA (800x600)
#define CAMERA_FRAMESIZE FRAMESIZE_VGA

// ---- Saat dilimi (Turkiye = UTC+3)
#define TIMEZONE "<+03>-3"

// ---- "Jarvis" uyandirma kelimesi (cihaz uzerinde, internetsiz)
// 1 = acik. Model dosyasi (srmodels_jarvis.bin) bir kez flash'a yuklenmeli (README).
#define WAKE_WORD 1
#define WAKE_SILENCE_MS 900   // konusma bittikten sonra bu kadar sessizlikte kayit biter
#define WAKE_LISTEN_MS 5000   // "Jarvis"ten sonra bu surede konusulmazsa vazgecilir
#define WAKE_MIN_RMS 300      // konusma esigi alt siniri (gurultulu ortamda artirin)
#define WAKE_GAIN 12          // "Jarvis" algilama icin mikrofon kazanci (duymuyorsa 16-20, bosuna uyaniyorsa 8)


// ---- Ses servisleri (hizlidan yavasa: Cartesia -> ElevenLabs -> Fish Audio)
// Fish Audio: https://fish.audio/app/developers/api-keys/
//      FISH_API_KEY  -> secrets.h

// ---- Bilgisayar baglantisi (jarvis_pc uygulamasi). Anahtar jarvis_pc/ayarlar.json ile ayni olmali.
//      PC_TOKEN  -> secrets.h
