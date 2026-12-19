// Yardimcilar: PSRAM tamponu, base64, JSON kacis, etiket ayiklama.
// Arduino'ya bagimli degil (PC'de de derlenip test edilebilir).
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

#ifdef ARDUINO
#include <esp_heap_caps.h>
static inline void *big_realloc(void *p, size_t n) {
  void *r = heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return r ? r : realloc(p, n);
}
#else
static inline void *big_realloc(void *p, size_t n) { return realloc(p, n); }
#endif

// Buyuyen bayt tamponu (ESP32'de PSRAM'de durur). Sonunda her zaman '\0' vardir.
struct PBuf {
  uint8_t *p = nullptr;
  size_t len = 0, cap = 0;
  bool oom = false;
  ~PBuf() { free(p); }
  void clear() { len = 0; if (p) p[0] = 0; }
  void release() { free(p); p = nullptr; len = cap = 0; }
  bool reserve(size_t n) {
    if (n + 1 <= cap) return true;
    size_t nc = cap ? cap : 4096;
    while (nc < n + 1) nc *= 2;
    void *np = big_realloc(p, nc);
    if (!np) { oom = true; return false; }
    p = (uint8_t *)np; cap = nc;
    return true;
  }
  void add(const void *d, size_t n) {
    if (!reserve(len + n)) return;
    memcpy(p + len, d, n); len += n; p[len] = 0;
  }
  void add(const char *s) { add(s, strlen(s)); }
  void add(const std::string &s) { add(s.data(), s.size()); }
  void addc(char c) { add(&c, 1); }
  const char *c_str() const { return p ? (const char *)p : ""; }

  // JSON string icerigi olarak (tirnaklar haric) kacisli ekler
  void addEsc(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
      unsigned char c = s[i];
      switch (c) {
        case '"': add("\\\""); break;
        case '\\': add("\\\\"); break;
        case '\n': add("\\n"); break;
        case '\r': add("\\r"); break;
        case '\t': add("\\t"); break;
        default:
          if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); add(b); }
          else addc((char)c);
      }
    }
  }
  void addEsc(const std::string &s) { addEsc(s.data(), s.size()); }

  // base64 kodlayip ekler
  void addB64(const uint8_t *d, size_t n) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (!reserve(len + (n + 2) / 3 * 4)) return;
    char *o = (char *)p + len;
    size_t i = 0;
    for (; i + 2 < n; i += 3) {
      uint32_t v = (d[i] << 16) | (d[i + 1] << 8) | d[i + 2];
      *o++ = T[v >> 18]; *o++ = T[(v >> 12) & 63]; *o++ = T[(v >> 6) & 63]; *o++ = T[v & 63];
    }
    if (i < n) {
      uint32_t v = d[i] << 16;
      if (i + 1 < n) v |= d[i + 1] << 8;
      *o++ = T[v >> 18]; *o++ = T[(v >> 12) & 63];
      *o++ = (i + 1 < n) ? T[(v >> 6) & 63] : '=';
      *o++ = '=';
    }
    len = o - (char *)p;
    p[len] = 0;
  }
};

// base64 cozer; gecersiz karakterleri (\n, \\ vb.) atlar. Yazilan bayt sayisini dondurur.
static inline size_t b64decode(const char *s, size_t n, uint8_t *out) {
  static int8_t R[256];
  static bool init = false;
  if (!init) {
    memset(R, -1, sizeof R);
    const char *T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (int i = 0; i < 64; i++) R[(uint8_t)T[i]] = i;
    R[(uint8_t)'-'] = 62; R[(uint8_t)'_'] = 63;  // base64url
    init = true;
  }
  uint32_t acc = 0;
  int bits = 0;
  size_t o = 0;
  for (size_t i = 0; i < n; i++) {
    uint8_t ch = (uint8_t)s[i];
    if (ch == '\\' && i + 1 < n) {  // JSON kacislari: \/  \n  = ('=') ...
      char e = s[i + 1];
      if (e == 'u' && i + 5 < n) {
        ch = (uint8_t)strtol(std::string(s + i + 2, 4).c_str(), nullptr, 16);
        i += 5;
      } else {
        ch = (e == '/') ? '/' : 0;
        i += 1;
      }
    }
    int8_t v = R[ch];
    if (v < 0) continue;
    acc = (acc << 6) | v;
    bits += 6;
    if (bits >= 8) { bits -= 8; out[o++] = (acc >> bits) & 0xFF; }
  }
  return o;
}

// <etiket>...</etiket> arasini dondurur (yoksa bos)
static inline std::string tagValue(const std::string &s, const char *tag) {
  std::string a = std::string("<") + tag + ">", b = std::string("</") + tag + ">";
  size_t i = s.find(a);
  if (i == std::string::npos) return "";
  i += a.size();
  size_t j = s.find(b, i);
  if (j == std::string::npos) j = s.size();
  std::string v = s.substr(i, j - i);
  size_t k = v.find_first_not_of(" \n\r\t");
  size_t e = v.find_last_not_of(" \n\r\t");
  return k == std::string::npos ? "" : v.substr(k, e - k + 1);
}

// Sesli okunacak metni temizler (markdown, URL)
static inline std::string cleanForSpeech(const std::string &in) {
  std::string out;
  out.reserve(in.size());
  for (size_t i = 0; i < in.size(); i++) {
    if (in.compare(i, 7, "http://") == 0 || in.compare(i, 8, "https://") == 0) {
      while (i < in.size() && in[i] != ' ' && in[i] != '\n') i++;
      out += "bağlantı ";
      continue;
    }
    char c = in[i];
    if (c == '*' || c == '#' || c == '`' || c == '_' || c == '|' || c == '>') continue;
    if (c == '<') {  // kalan etiketleri at
      size_t j = in.find('>', i);
      if (j != std::string::npos && j - i < 20) { i = j; continue; }
    }
    out += (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
  }
  return out;
}

// JSON icinde "anahtar": "deger" degerinin baslangicini bulur (buyuk base64 icin, kopyalamadan)
static inline const char *findJsonString(const char *json, const char *key, size_t *outLen,
                                         const char *from = nullptr) {
  std::string k = std::string("\"") + key + "\"";
  const char *p = strstr(from ? from : json, k.c_str());
  if (!p) return nullptr;
  p += k.size();
  while (*p == ' ' || *p == ':' || *p == '\n' || *p == '\r' || *p == '\t') p++;
  if (*p != '"') return nullptr;
  p++;
  const char *e = p;
  while (*e && !(*e == '"' && e[-1] != '\\')) e++;
  *outLen = e - p;
  return p;
}
