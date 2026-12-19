// Bilgisayar baglantisi (jarvis_pc uygulamasi ile).
//   Kesif : bilgisayar UDP 8771'e "JARVIS-PC <port> <ad>" yayinlar; kart bunu duyunca baglanir.
//           Son bilinen bilgisayar IP'si hafizada tutulur, acilista once ona denenir.
//   Kanal : TCP, satir satir JSON (NDJSON). Ilk mesaj {"t":"hello","token":...}.
//     kart -> pc : hello, pong, log (Seri cikti akisi), cmd {id,a,arg}
//     pc -> kart : welcome, deny, ping, res {id,ok,msg}, ask {text} (arayuzden JARVIS'e soru)
#pragma once
#include <WiFi.h>
#include <WiFiUdp.h>
#include <NetworkClient.h>
#include <Preferences.h>
#include <ArduinoJson.h>

#ifndef PC_TOKEN
#define PC_TOKEN ""
#endif
#define PC_UDP_PORT 8771

static NetworkClient pcCli;
static WiFiUDP pcUdp;
static SemaphoreHandle_t pcTxLock = nullptr, pcResSem = nullptr;
static volatile bool pcConnected = false;
static String pcHostName;
static IPAddress pcAddr;
static uint16_t pcPort = 0;
static volatile uint32_t pcWaitId = 0;
static uint32_t pcNextId = 1;
static bool pcResOk = false;
static String pcResMsg;

static bool pcSendJson(JsonDocument &d) {
  if (!pcConnected && d["t"] != "hello") return false;
  String s;
  serializeJson(d, s);
  s += '\n';
  xSemaphoreTake(pcTxLock, portMAX_DELAY);
  size_t n = pcCli.write((const uint8_t *)s.c_str(), s.length());
  xSemaphoreGive(pcTxLock);
  return n == s.length();
}

// Cekilen fotografi bilgisayara gonderir (arayuzde ~20 sn gorunur, diske yazilmaz).
// Bicim: {"t":"photo","n":<bayt>,"q":"soru"}\n ardindan n bayt JPEG.
static bool pcSendPhoto(const uint8_t *jpg, size_t len, const std::string &question) {
  if (!pcConnected || !jpg || !len) return false;
  JsonDocument d;
  d["t"] = "photo"; d["n"] = (uint32_t)len; d["q"] = question.c_str();
  String h;
  serializeJson(d, h);
  h += '\n';
  uint32_t t0 = millis();
  xSemaphoreTake(pcTxLock, portMAX_DELAY);  // baslik ve veri araya log girmeden ard arda gitmeli
  bool ok = pcCli.write((const uint8_t *)h.c_str(), h.length()) == h.length();
  for (size_t off = 0; ok && off < len;) {
    size_t n = pcCli.write(jpg + off, len - off > 4096 ? 4096 : len - off);
    if (!n) ok = false;
    off += n;
    if (millis() - t0 > 5000) ok = false;  // ag takildiysa ana donguyu bekletme
  }
  xSemaphoreGive(pcTxLock);
  if (ok) Log.printf("[PC] fotograf gonderildi (%u KB, %lu ms)\n", (unsigned)(len / 1024), millis() - t0);
  else { Log.println("[PC] fotograf gonderilemedi"); pcCli.stop(); pcConnected = false; }
  return ok;
}

// Ana donguden: bilgisayarda bir is yaptir, sonucu bekle.
static bool pcCommand(const std::string &verb, const std::string &arg, std::string &msg, uint32_t timeoutMs) {
  if (!pcConnected) { msg = "Bilgisayar bağlı değil " USER_TITLE "."; return false; }
  JsonDocument d;
  uint32_t id = pcNextId++;
  d["t"] = "cmd"; d["id"] = id; d["a"] = verb.c_str(); d["arg"] = arg.c_str();
  xSemaphoreTake(pcResSem, 0);  // eski sonuc kalmasin
  pcWaitId = id;
  uint32_t t0 = millis();
  if (!pcSendJson(d)) { pcWaitId = 0; msg = "Bilgisayara komut gönderemedim."; return false; }
  if (xSemaphoreTake(pcResSem, pdMS_TO_TICKS(timeoutMs)) != pdTRUE) {
    pcWaitId = 0;
    msg = "Bilgisayar cevap vermedi.";
    Log.printf("[PC] %s %s -> cevap yok (%lu ms)\n", verb.c_str(), arg.c_str(), millis() - t0);
    return false;
  }
  msg = pcResMsg.c_str();
  Log.printf("[PC] %s %s -> %s (%lu ms) %s\n", verb.c_str(), arg.c_str(), pcResOk ? "tamam" : "olmadi",
             millis() - t0, pcResMsg.c_str());
  return pcResOk;
}

static void pcDrop(const char *why) {
  if (pcConnected) Log.printf("[PC] baglanti koptu (%s)\n", why);
  pcConnected = false;
  pcCli.stop();
}

static bool pcConnect(IPAddress ip, uint16_t port) {
  pcCli.stop();
  uint32_t t0 = millis();
  if (!pcCli.connect(ip, port, 1500)) return false;
  pcCli.setNoDelay(true);
  JsonDocument d;
  d["t"] = "hello"; d["token"] = PC_TOKEN; d["ad"] = "JARVIS"; d["rssi"] = WiFi.RSSI(); d["fw"] = __DATE__;
  pcSendJson(d);
  // welcome / deny bekle
  String line;
  while (millis() - t0 < 3500) {
    while (pcCli.available()) {
      char c = pcCli.read();
      if (c == '\n') {
        JsonDocument r;
        if (deserializeJson(r, line) == DeserializationError::Ok) {
          if (r["t"] == "welcome") {
            pcHostName = (const char *)(r["host"] | "?");
            pcAddr = ip; pcPort = port;
            pcConnected = true;
            Log.printf("[PC] %s bilgisayarina baglandi (%s:%u, %lu ms)\n", pcHostName.c_str(),
                       ip.toString().c_str(), port, millis() - t0);
            return true;
          }
          if (r["t"] == "deny") {
            Log.println("[PC] bilgisayar reddetti: PC_TOKEN, jarvis_pc/ayarlar.json'daki anahtarla ayni olmali");
            pcCli.stop();
            return false;
          }
        }
        line = "";
      } else if (line.length() < 512) line += c;
    }
    delay(10);
  }
  pcCli.stop();
  return false;
}

static void pcHandle(const String &line, uint32_t &lastRx) {
  JsonDocument m;
  if (deserializeJson(m, line) != DeserializationError::Ok) return;
  lastRx = millis();
  const char *t = m["t"] | "";
  if (!strcmp(t, "ping")) {
    JsonDocument p;
    p["t"] = "pong"; p["rssi"] = WiFi.RSSI();
    pcSendJson(p);
  } else if (!strcmp(t, "res")) {
    if (m["id"].as<uint32_t>() == pcWaitId && pcWaitId) {
      pcResOk = m["ok"] | false;
      pcResMsg = (const char *)(m["msg"] | "");
      pcWaitId = 0;
      xSemaphoreGive(pcResSem);
    }
  } else if (!strcmp(t, "ask")) {
    const char *q = m["text"] | "";
    if (*q && webCmdQueue) {
      char b[WEB_CMD_MAX];
      strlcpy(b, q, sizeof b);
      xQueueSend(webCmdQueue, b, 0);
    }
  }
}

static void pcTask(void *) {
  Preferences pp;
  pp.begin("pclink", false);
  uint32_t lastTry = 0, lastRx = 0, logPos = 0;
  bool udpOn = false;
  String rx;
  for (;;) {
    if (WiFi.status() != WL_CONNECTED) {
      if (pcConnected) pcDrop("Wi-Fi yok");
      if (udpOn) { pcUdp.stop(); udpOn = false; }
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    if (!pcConnected) {
      if (!udpOn) udpOn = pcUdp.begin(PC_UDP_PORT);
      // 1) yayin duyulduysa ona baglan
      int n = pcUdp.parsePacket();
      if (n > 0) {
        char b[96];
        int len = pcUdp.read(b, sizeof b - 1);
        b[len < 0 ? 0 : len] = 0;
        unsigned port = 0;
        if (sscanf(b, "JARVIS-PC %u", &port) == 1 && port) {
          IPAddress ip = pcUdp.remoteIP();
          if (pcConnect(ip, port)) {
            pp.putString("ip", ip.toString());
            pp.putUShort("port", port);
          }
          lastTry = millis();
        }
      }
      // 2) yayin yoksa son bilinen bilgisayari dene (10 sn'de bir)
      if (!pcConnected && millis() - lastTry > 10000) {
        lastTry = millis();
        IPAddress ip;
        if (ip.fromString(pp.getString("ip", ""))) pcConnect(ip, pp.getUShort("port", 8770));
      }
      if (pcConnected) {
        if (udpOn) { pcUdp.stop(); udpOn = false; }
        lastRx = millis();
        // baglaninca son ~3 KB log'u da gonder (arayuzde baglam olsun)
        String tmp;
        uint32_t end = Log.read(0xFFFFFFFF, tmp, 1);  // gecersiz 'from' -> sona konumlanir
        logPos = end > 3000 ? end - 3000 : 0;
        rx = "";
      }
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }

    // ---- bagli: gelenleri oku
    while (pcCli.available()) {
      char c = pcCli.read();
      if (c == '\n') { pcHandle(rx, lastRx); rx = ""; }
      else if (rx.length() < 1024) rx += c;
    }
    if (!pcCli.connected()) { pcDrop("bilgisayar kapatti"); continue; }
    if (millis() - lastRx > 12000) { pcDrop("12 sn sessiz"); continue; }

    // ---- log akisi
    String out;
    uint32_t next = Log.read(logPos, out, 1400);
    if (out.length()) {
      // yarim kalan UTF-8 karakteri bir sonraki parcaya birak
      int cut = out.length(), k = cut - 1, back = 0;
      while (k >= 0 && back < 3 && ((uint8_t)out[k] & 0xC0) == 0x80) { k--; back++; }
      if (k >= 0) {
        uint8_t lead = out[k];
        int need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        if (need > back + 1) cut = k;
      }
      next -= out.length() - cut;
      out.remove(cut);
      JsonDocument d;
      d["t"] = "log"; d["s"] = out;
      if (!pcSendJson(d)) { pcDrop("gonderilemedi"); continue; }
    }
    logPos = next;
    vTaskDelay(pdMS_TO_TICKS(out.length() >= 1000 ? 5 : 40));
  }
}

static void pcLinkBegin() {
  if (pcTxLock) return;
  if (!strlen(PC_TOKEN)) Log.println("[PC] uyari: config.h'de PC_TOKEN yok; bilgisayar baglantisi reddedilecek");
  pcTxLock = xSemaphoreCreateMutex();
  pcResSem = xSemaphoreCreateBinary();
  xTaskCreatePinnedToCore(pcTask, "pclink", 6144, nullptr, 1, nullptr, 0);
}

static const char *pcStatus() {
  static char b[96];
  if (pcConnected) snprintf(b, sizeof b, "bagli (%s, %s)", pcHostName.c_str(), pcAddr.toString().c_str());
  else snprintf(b, sizeof b, "bagli degil");
  return b;
}
