// Bluetooth (BLE) ile Wi-Fi kurulumu: "JARVIS Kontrol" Android uygulamasi baglanir,
// kartin gordugu aglari okur, secilen agin adini ve sifresini yazar.
// Bellek icin Bluetooth sadece bu modda acilir; kurulum bitince kart yeniden baslar.
// (led, beep, errorBeep, prefs ve Log ana dosyada tanimli; bu dosya onlardan sonra eklenir.)
#pragma once
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLE2902.h>

#define SETUP_SVC  "a7f3c2e0-5b1d-4c8e-9f2a-1d3b5e7c9a01"
#define SETUP_NETS "a7f3c2e0-5b1d-4c8e-9f2a-1d3b5e7c9a02"  // oku: [{"s":ad,"r":rssi,"k":sifreli}]
#define SETUP_CRED "a7f3c2e0-5b1d-4c8e-9f2a-1d3b5e7c9a03"  // yaz: "ad\nsifre"  ya da  "tara"
#define SETUP_STAT "a7f3c2e0-5b1d-4c8e-9f2a-1d3b5e7c9a04"  // oku/bildir: bekliyor|taraniyor|tarandi|baglaniyor|ok <ip>|hata
#define SETUP_TIMEOUT_MS (10UL * 60 * 1000)                 // islem yapilmazsa 10 dk sonra yeniden baslar

static BLECharacteristic *bleNets = nullptr, *bleStat = nullptr;
static volatile bool bleGotCred = false, bleWantScan = false;
static String bleSsid, blePass;

// En guclu sinyalden zayifa, tekrarsiz ag listesi (BLE okuma siniri ~500 bayt).
static String setupScanJson() {
  WiFi.disconnect();
  int n = WiFi.scanNetworks();
  std::vector<int> idx;
  for (int i = 0; i < n; i++) {
    if (WiFi.SSID(i).isEmpty()) continue;
    bool dup = false;
    for (int j : idx) if (WiFi.SSID(j) == WiFi.SSID(i)) { dup = true; break; }
    if (!dup) idx.push_back(i);
  }
  std::sort(idx.begin(), idx.end(), [](int a, int b) { return WiFi.RSSI(a) > WiFi.RSSI(b); });
  String js = "[";
  for (int i : idx) {
    String s = WiFi.SSID(i);
    String e;
    for (char c : s) { if (c == '"' || c == '\\') e += '\\'; if ((uint8_t)c >= 0x20) e += c; }
    String item = String(js.length() > 1 ? "," : "") + "{\"s\":\"" + e + "\",\"r\":" + WiFi.RSSI(i) +
                  ",\"k\":" + (WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? 0 : 1) + "}";
    if (js.length() + item.length() + 1 > 500) break;
    js += item;
  }
  js += "]";
  WiFi.scanDelete();
  Log.printf("[KURULUM] %d ag bulundu\n", (int)idx.size());
  return js;
}

class SetupCredCb : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) override {
    String v = c->getValue();
    if (v == "tara") { bleWantScan = true; return; }
    int nl = v.indexOf('\n');
    if (nl < 1) return;
    bleSsid = v.substring(0, nl);
    blePass = v.substring(nl + 1);
    bleGotCred = true;
  }
};

class SetupServerCb : public BLEServerCallbacks {
  void onConnect(BLEServer *) override { Log.println("[KURULUM] telefon baglandi"); }
  void onDisconnect(BLEServer *) override {
    Log.println("[KURULUM] telefon ayrildi");
    BLEDevice::startAdvertising();
  }
};

static void setupStatus(const String &s) {
  bleStat->setValue(s);
  bleStat->notify();
  Log.printf("[KURULUM] durum: %s\n", s.c_str());
}

// Bitince kart yeniden baslar (geri donmez).
static void runBleSetup(const char *why) {
  Log.printf("\n[KURULUM] Bluetooth Wi-Fi kurulum modu (%s).\n"
             "[KURULUM] Telefonda \"JARVIS Kontrol\" uygulamasini acip \"JARVIS'i bul\"a dokunun.\n", why);
  prefs.putBool("setup", false);  // takilip kalmasin: sonraki acilis normal
  WiFi.mode(WIFI_STA);
  String nets = setupScanJson();

  BLEDevice::init("JARVIS");
  BLEDevice::setMTU(247);
  BLEServer *srv = BLEDevice::createServer();
  srv->setCallbacks(new SetupServerCb());
  BLEService *svc = srv->createService(SETUP_SVC);
  bleNets = svc->createCharacteristic(SETUP_NETS, BLECharacteristic::PROPERTY_READ);
  bleNets->setValue(nets);
  BLECharacteristic *cred = svc->createCharacteristic(SETUP_CRED, BLECharacteristic::PROPERTY_WRITE);
  cred->setCallbacks(new SetupCredCb());
  bleStat = svc->createCharacteristic(SETUP_STAT, BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);
  bleStat->addDescriptor(new BLE2902());
  bleStat->setValue("bekliyor");
  svc->start();
  BLEAdvertising *adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(SETUP_SVC);
  adv->setScanResponse(true);
  BLEDevice::startAdvertising();
  Log.println("[KURULUM] Bluetooth acik, \"JARVIS\" adiyla gorunuyor.");
  beep(784, 90); beep(784, 90);

  uint32_t t0 = millis();
  while (millis() - t0 < SETUP_TIMEOUT_MS) {
    led((millis() / 500) % 2);  // yavas yanip sonen LED = kurulum modu
    if (bleWantScan) {
      bleWantScan = false;
      t0 = millis();
      setupStatus("taraniyor");
      bleNets->setValue(setupScanJson());
      setupStatus("tarandi");
    }
    if (bleGotCred) {
      bleGotCred = false;
      t0 = millis();
      setupStatus("baglaniyor");
      Log.printf("[KURULUM] \"%s\" agina baglaniliyor...\n", bleSsid.c_str());  // sifre yazilmaz
      WiFi.begin(bleSsid.c_str(), blePass.c_str());
      uint32_t t1 = millis();
      while (WiFi.status() != WL_CONNECTED && millis() - t1 < 15000) delay(200);
      if (WiFi.status() == WL_CONNECTED) {
        prefs.putString("ssid", bleSsid);
        prefs.putString("pass", blePass);
        setupStatus("ok " + WiFi.localIP().toString());
        Log.println("[KURULUM] Kaydedildi. Kart yeniden basliyor...");
        beep(523, 90); beep(784, 90); beep(1047, 140);
        delay(2500);  // telefon bildirimi alsin
        ESP.restart();
      }
      WiFi.disconnect();
      setupStatus("hata");
      errorBeep();
    }
    if (Serial.available()) {
      String l = Serial.readStringUntil('\n');
      l.trim();
      if (l == "/iptal") break;
    }
    delay(50);
  }
  Log.println("[KURULUM] Kurulum modundan cikiliyor, kart yeniden basliyor.");
  delay(300);
  ESP.restart();
}
