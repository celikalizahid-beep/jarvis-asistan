// HTTP yardimcilari (Arduino otomatik prototipleri struct'lardan once koydugu icin ayri dosyada).
#pragma once
#include <Arduino.h>
#include <NetworkClientSecure.h>
#include "util.h"

static String readLine(NetworkClientSecure &c, uint32_t timeoutMs) {
  String s;
  uint32_t t0 = millis();
  while (millis() - t0 < timeoutMs) {
    while (c.available()) {
      char ch = c.read();
      if (ch == '\n') { s.trim(); return s; }
      s += ch;
    }
    if (!c.connected() && !c.available()) break;
    delay(2);
  }
  s.trim();
  return s;
}

// HTTP cevap govdesi okuyucu (chunked / content-length / kapanana kadar)
struct Body {
  NetworkClientSecure *c = nullptr;
  bool chunked = false, closeAfter = false, done = false, err = false;
  long left = -1;  // icerik ya da parcada kalan bayt; -1 = henuz parca yok / kapanana kadar

  // >0 okunan bayt, 0 = govde bitti, -1 = hata / zaman asimi
  int read(uint8_t *buf, size_t max, uint32_t timeoutMs) {
    if (done) return 0;
    if (chunked && left <= 0) {
      if (left == 0) readLine(*c, timeoutMs);  // onceki parcanin CRLF'si
      String sz = readLine(*c, timeoutMs);
      long n = strtol(sz.c_str(), nullptr, 16);
      if (sz.length() == 0 || n < 0) { err = done = true; return -1; }
      if (n == 0) {  // son parca: bos satira kadar trailer
        while (readLine(*c, 2000).length() > 0) {}
        done = true;
        return 0;
      }
      left = n;
    }
    if (!chunked && left == 0) { done = true; return 0; }
    uint32_t t0 = millis();
    for (;;) {
      int a = c->available();
      if (a > 0) {
        size_t want = max;
        if (left >= 0 && (size_t)left < want) want = (size_t)left;
        if ((size_t)a < want) want = (size_t)a;
        int r = c->read(buf, want);
        if (r > 0) {
          if (left >= 0) left -= r;
          return r;
        }
      }
      if (!c->connected()) {
        done = true;
        closeAfter = true;
        if (left > 0 || chunked) { err = true; return -1; }
        return 0;  // "kapanana kadar" govdesi bitti
      }
      if (millis() - t0 > timeoutMs) { err = done = true; return -1; }
      delay(1);
    }
  }
};

struct TtsState {
  bool started = false;
  uint32_t t0 = 0, firstMs = 0;
  size_t events = 0;
  PBuf dec;
};

