// Seri Monitor ciktisinin Wi-Fi uzerinden izlenmesi.
// Log.printf(...) hem USB Seri'ye yazar hem de PSRAM'deki halka tampona koyar.
// Ag uzerinden (telefon uygulamasi ya da tarayici, http://<kart IP>/):
//   GET /log?from=N  -> N. bayttan sonraki ciktilar (X-Next basliginda yeni N)
//   GET /cmd?c=...   -> Seri Monitor'e yazilmis gibi komut / soru
//   GET /info        -> kisa durum (JSON)
#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>

class LogTee : public Print {
 public:
  static const size_t CAP = 32 * 1024;
  void begin() {
    // USB bagliyken bilgisayarda Seri Monitor kapaliysa her yazim 2 sn'ye kadar bekliyordu
    // (cekirdek: 20 x 100 ms). Kisa bekle; okuyan yoksa seri yazimi gecici olarak birak.
    Serial.setTxTimeoutMs(2);
    if (!buf) buf = (char *)ps_malloc(CAP);
    if (!tmp) tmp = (char *)ps_malloc(TMP);
  }
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t *p, size_t n) override {
    // Takildiysa: USB tamponu bosalana (biri okumaya baslayana) kadar seri porta yazma.
    if (!serialStall || Serial.availableForWrite() >= 200) serialStall = Serial.write(p, n) < n;
    if (buf && n) {
      portENTER_CRITICAL(&mux);
      for (size_t i = 0; i < n; i++) buf[(total + i) % CAP] = (char)p[i];
      total += n;
      portEXIT_CRITICAL(&mux);
    }
    return n;
  }
  // 'from'dan itibaren en fazla 'max' bayt; 'from' cok eskiyse en eskiden baslar. Yeni konumu dondurur.
  uint32_t read(uint32_t from, String &out, size_t max) {
    if (!buf || !tmp) return 0;
    if (max > TMP) max = TMP;
    portENTER_CRITICAL(&mux);
    uint32_t end = total;
    uint32_t oldest = end > CAP ? end - CAP : 0;
    if (from < oldest || from > end) from = from > end ? end : oldest;
    size_t n = end - from;
    if (n > max) n = max;
    for (size_t i = 0; i < n; i++) tmp[i] = buf[(from + i) % CAP];
    portEXIT_CRITICAL(&mux);
    out.concat(tmp, n);
    return from + n;
  }

 private:
  static const size_t TMP = 4096;
  char *buf = nullptr, *tmp = nullptr;  // ikisi de PSRAM'de (dahili bellek TLS'e kalsin)
  uint32_t total = 0;
  volatile bool serialStall = false;
  portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
};

LogTee Log;

static WebServer web(80);
static QueueHandle_t webCmdQueue = nullptr;  // ana donguye giden komutlar
#define WEB_CMD_MAX 200

static const char WEB_PAGE[] PROGMEM = R"HTML(<!DOCTYPE html><html lang="tr"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>JARVIS Log</title>
<style>body{margin:0;background:#0b1117;color:#cfe8ef;font:14px system-ui}header{padding:10px 12px;background:#101a22}
pre{margin:0;padding:10px 12px;white-space:pre-wrap;font:12px/1.4 ui-monospace,monospace;height:calc(100vh - 110px);overflow:auto}
form{display:flex;gap:6px;padding:8px 12px;background:#101a22}input{flex:1;padding:8px;background:#0b1117;color:#fff;border:1px solid #2a3a46;border-radius:6px}
button{padding:8px 12px;background:#1d6f8a;color:#fff;border:0;border-radius:6px}</style></head><body>
<header>JARVIS - canli Seri Monitor</header><pre id="l"></pre>
<form id="f"><input id="c" placeholder="/durum ya da soru" autocomplete="off"><button>Gonder</button></form>
<script>let n=0;const l=document.getElementById('l');
async function p(){try{const r=await fetch('/log?from='+n);n=+r.headers.get('X-Next');const t=await r.text();
if(t){const b=l.scrollTop+l.clientHeight>=l.scrollHeight-20;l.textContent=(l.textContent+t).slice(-60000);if(b)l.scrollTop=l.scrollHeight;}
setTimeout(p,t.length>=4000?50:600);}catch(e){setTimeout(p,2000);}}p();
document.getElementById('f').onsubmit=e=>{e.preventDefault();const c=document.getElementById('c');if(c.value)fetch('/cmd?c='+encodeURIComponent(c.value));c.value='';};
</script></body></html>)HTML";

static void webTask(void *) {
  for (;;) {
    web.handleClient();
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

static void webBegin() {
  if (webCmdQueue) return;
  webCmdQueue = xQueueCreate(4, WEB_CMD_MAX);
  web.on("/", [] { web.send_P(200, "text/html; charset=utf-8", WEB_PAGE); });
  web.on("/log", [] {
    String out;
    uint32_t next = Log.read(strtoul(web.arg("from").c_str(), nullptr, 10), out, 4000);
    web.sendHeader("X-Next", String(next));
    web.sendHeader("Access-Control-Expose-Headers", "X-Next");
    web.sendHeader("Cache-Control", "no-store");
    web.send(200, "text/plain; charset=utf-8", out);
  });
  web.on("/cmd", [] {
    String c = web.arg("c");
    c.trim();
    if (c.isEmpty() || c.length() >= WEB_CMD_MAX) { web.send(400, "text/plain", "bos ya da cok uzun"); return; }
    char b[WEB_CMD_MAX];
    strlcpy(b, c.c_str(), sizeof b);
    bool ok = xQueueSend(webCmdQueue, b, 0) == pdTRUE;
    web.send(ok ? 200 : 503, "text/plain", ok ? "ok" : "mesgul");
  });
  web.on("/info", [] {
    char j[160];
    snprintf(j, sizeof j, "{\"ad\":\"JARVIS\",\"ip\":\"%s\",\"rssi\":%d,\"heap\":%u,\"sure\":%lu}",
             WiFi.localIP().toString().c_str(), WiFi.RSSI(), ESP.getFreeHeap(), millis() / 1000);
    web.send(200, "application/json", j);
  });
  web.onNotFound([] { web.send(404, "text/plain", "yok"); });
  web.begin();
  if (MDNS.begin("jarvis")) MDNS.addService("http", "tcp", 80);
  xTaskCreatePinnedToCore(webTask, "web", 4096, nullptr, 1, nullptr, 0);
}

// Uygulamadan / tarayicidan gelen komut varsa al.
static bool webCmdTake(String &line) {
  if (!webCmdQueue) return false;
  char b[WEB_CMD_MAX];
  if (xQueueReceive(webCmdQueue, b, 0) != pdTRUE) return false;
  line = b;
  return true;
}
