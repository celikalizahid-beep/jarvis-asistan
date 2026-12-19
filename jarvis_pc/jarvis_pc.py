# -*- coding: utf-8 -*-
"""
JARVIS PC - masadaki JARVIS (ESP32) ile bilgisayar arasindaki ara uygulama.

Baglanti (ayni Wi-Fi agi):
  * Kesif : Bilgisayar her 2 sn UDP 8771'e yayin yapar  ->  "JARVIS-PC 8770 <bilgisayar adi>"
  * Kanal : Kart bilgisayara TCP 8770 ile baglanir; mesajlar satir satir JSON (NDJSON).
            Kalici baglanti + TCP_NODELAY: komut basina ~5-20 ms. Ilk mesajda ortak anahtar (token) dogrulanir.
  * Arayuz: http://127.0.0.1:8777 (sadece bu bilgisayardan erisilir), canli olaylar SSE ile.

Sadece Python standart kutuphanesi kullanir; kurulum gerekmez.  Calistir:  py jarvis_pc.py
"""
import ctypes, ctypes.wintypes as wt, datetime, difflib, json, os, queue, re, secrets, shutil, socket, subprocess
import urllib.parse, urllib.request, winreg
import sys, threading, time, unicodedata, webbrowser
from collections import deque
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

APP_DIR = os.path.dirname(os.path.abspath(__file__))
WEB_DIR = os.path.join(APP_DIR, "web")
LOG_DIR = os.path.join(APP_DIR, "loglar")
CFG_PATH = os.path.join(APP_DIR, "ayarlar.json")
VERSION = "1.0"

# ------------------------------------------------------------------ ayarlar
DEFAULTS = {"token": "", "tcp_port": 8770, "udp_port": 8771, "ui_port": 8777,
            "serbest_komut": "onayli",  # kapali | onayli | acik   (PowerShell komutlari)
            "arayuzu_ac": True}

SECRETS_H = os.path.join(APP_DIR, "..", "jarvis_esp32", "secrets.h")

def token_from_secrets():
    """Eslesme anahtari kartla ayni dosyadan gelir: jarvis_esp32/secrets.h -> PC_TOKEN."""
    try:
        with open(SECRETS_H, encoding="utf-8") as f:
            m = re.search(r'^#define\s+PC_TOKEN\s+"([^"]*)"', f.read(), re.M)
        return m.group(1) if m else ""
    except OSError:
        return ""

def load_cfg():
    cfg = dict(DEFAULTS)
    if os.path.exists(CFG_PATH):
        with open(CFG_PATH, encoding="utf-8") as f:
            cfg.update(json.load(f))
    tok = token_from_secrets()
    if tok:
        cfg["token"] = tok
    elif not cfg["token"]:
        cfg["token"] = secrets.token_hex(12)
        print("UYARI: jarvis_esp32/secrets.h icinde PC_TOKEN yok. Karta su anahtari yazin:", cfg["token"])
    save_cfg(cfg)
    return cfg

def save_cfg(cfg):
    with open(CFG_PATH, "w", encoding="utf-8") as f:
        json.dump(cfg, f, ensure_ascii=False, indent=2)

CFG = load_cfg()

# ------------------------------------------------------------------ olaylar + log
class Bus:
    """Arayuze giden canli olaylar (SSE) + log dosyasi."""
    def __init__(self):
        self.subs, self.hist, self.lock = [], deque(maxlen=600), threading.Lock()
        os.makedirs(LOG_DIR, exist_ok=True)

    def emit(self, kind, **data):
        ev = {"k": kind, "ts": time.time(), **data}
        with self.lock:
            if kind in ("log", "jlog", "cmd", "res", "conn", "ask"):
                self.hist.append(ev)
            for q in list(self.subs):
                try: q.put_nowait(ev)
                except queue.Full: pass
        if kind in ("log", "cmd", "res", "conn", "ask"):
            line = data.get("msg") or json.dumps(data, ensure_ascii=False)
            self._file(f"[{kind.upper()}] {line}")
        elif kind == "jlog":
            self._file(data.get("text", "").rstrip("\n"), raw=True)

    def _file(self, line, raw=False):
        now = datetime.datetime.now()
        path = os.path.join(LOG_DIR, now.strftime("jarvis_%Y-%m-%d.log"))
        try:
            with open(path, "a", encoding="utf-8") as f:
                if raw: f.write(line + "\n")
                else:   f.write(now.strftime("%H:%M:%S ") + line + "\n")
        except OSError:
            pass

    def subscribe(self):
        q = queue.Queue(maxsize=1000)
        with self.lock:
            self.subs.append(q)
            backlog = list(self.hist)
        return q, backlog

    def unsubscribe(self, q):
        with self.lock:
            if q in self.subs: self.subs.remove(q)

BUS = Bus()
def log(msg, level="info"):
    print(time.strftime("%H:%M:%S"), msg, flush=True)
    BUS.emit("log", msg=msg, level=level)

# ------------------------------------------------------------------ metin yardimcilari
TR = str.maketrans("İIçğıöşüÇĞÖŞÜâîû", "iicgiosucgosuaiu")
def norm(s):
    s = (s or "").translate(TR).lower()
    s = unicodedata.normalize("NFKD", s)
    s = "".join(c for c in s if not unicodedata.combining(c))
    return " ".join("".join(c if c.isalnum() else " " for c in s).split())

GENERIC = {"gugl", "maykrosoft", "mikrosoft", "vindovs", "adob", "mozila", "apl", "studio", "ap", "uygulama"}

def sound_key(s):
    """Ingilizce adlari Turkce okunusa cevirir; sesle yaziya dokulen adlarla karsilastirmak icin:
    'Claude' -> 'klod', 'Steam' -> 'stim', 'Excel' -> 'eksel', 'WhatsApp' -> 'vatsap', 'Discord' -> 'diskord'."""
    s = " ".join(norm(s).split())
    for a, b in (("tion", "sin"), ("ph", "f"), ("wh", "v"), ("sh", "s"), ("ch", "k"), ("ck", "k"), ("th", "t"),
                 ("qu", "kv"), ("gh", ""), ("x", "ks"), ("au", "o"), ("aw", "o"), ("ou", "u"), ("oo", "u"),
                 ("ee", "i"), ("ea", "i"), ("ai", "ey"), ("ay", "ey"), ("w", "v"), ("j", "c"), ("q", "k")):
        s = s.replace(a, b)
    s = re.sub(r"c(?=[eiy])", "s", s)             # Excel -> eksel
    s = s.replace("c", "k")                       # Discord -> diskord
    s = re.sub(r"(?<=[^aeiou ])e\b", "", s)       # sondaki sessiz e: Claude -> klod, Chrome -> krom
    s = re.sub(r"(?<=[^aeiou ])y\b", "i", s)
    s = re.sub(r"(.)\1", r"\1", s)              # cift harf: WhatsApp -> vatsap
    return s

# ------------------------------------------------------------------ uygulama dizini
ALIASES = {  # norm(ad) -> (calistir, kapatma icin exe)
    "hesap makinesi": ("calc.exe", "CalculatorApp.exe"), "calculator": ("calc.exe", "CalculatorApp.exe"),
    "not defteri": ("notepad.exe", "notepad.exe"), "notepad": ("notepad.exe", "notepad.exe"),
    "dosya gezgini": ("explorer.exe", None), "gezgin": ("explorer.exe", None), "dosyalar": ("explorer.exe", None),
    "ayarlar": ("ms-settings:", "SystemSettings.exe"), "gorev yoneticisi": ("taskmgr.exe", "Taskmgr.exe"),
    "terminal": ("wt.exe", "WindowsTerminal.exe"), "komut istemi": ("cmd.exe", "cmd.exe"),
    "powershell": ("powershell.exe", "powershell.exe"), "paint": ("mspaint.exe", "mspaint.exe"),
    "denetim masasi": ("control.exe", None), "ekran alintisi": ("ms-screenclip:", None),
    "kamera": ("microsoft.windows.camera:", "WindowsCamera.exe"), "takvim": ("outlookcal:", None),
    "magaza": ("ms-windows-store:", "WinStore.App.exe"), "saat": ("ms-clock:", "Time.exe"),
    # Ingilizce adlar (Windows Turkce oldugu icin dizinde Turkce gecerler)
    "calc": ("calc.exe", "CalculatorApp.exe"), "settings": ("ms-settings:", "SystemSettings.exe"),
    "file explorer": ("explorer.exe", None), "explorer": ("explorer.exe", None),
    "task manager": ("taskmgr.exe", "Taskmgr.exe"), "control panel": ("control.exe", None),
    "camera": ("microsoft.windows.camera:", "WindowsCamera.exe"), "store": ("ms-windows-store:", "WinStore.App.exe"),
    "microsoft store": ("ms-windows-store:", "WinStore.App.exe"), "clock": ("ms-clock:", "Time.exe"),
    "snipping tool": ("ms-screenclip:", None), "cmd": ("cmd.exe", "cmd.exe"), "command prompt": ("cmd.exe", "cmd.exe"),
    "windows terminal": ("wt.exe", "WindowsTerminal.exe"), "calendar": ("outlookcal:", None),
}
FOLDERS = {"indirilenler": "Downloads", "indirmeler": "Downloads", "belgeler": "Documents",
           "masaustu": "Desktop", "resimler": "Pictures", "muzik": "Music", "videolar": "Videos"}

class AppIndex:
    """Baslat menusundeki kisayollar + Store uygulamalari (arka planda bir kez taranir)."""
    PS = r"""
$ErrorActionPreference='SilentlyContinue'
$sh=New-Object -ComObject WScript.Shell
$r=@()
foreach($d in @("$env:ProgramData\Microsoft\Windows\Start Menu\Programs","$env:APPDATA\Microsoft\Windows\Start Menu\Programs")){
  Get-ChildItem $d -Recurse -Filter *.lnk | ForEach-Object {
    $t=$sh.CreateShortcut($_.FullName).TargetPath
    $r+=[pscustomobject]@{n=$_.BaseName;p=$_.FullName;t=$t;id=''}
  }
}
Get-StartApps | ForEach-Object { $r+=[pscustomobject]@{n=$_.Name;p='';t='';id=$_.AppID} }
$r | ConvertTo-Json -Compress
"""
    def __init__(self):
        self.apps, self.ready = [], False
        threading.Thread(target=self._scan, daemon=True).start()

    def _scan(self):
        try:
            out = subprocess.run(["powershell", "-NoProfile", "-Command", self.PS], capture_output=True,
                                 timeout=90, creationflags=0x08000000).stdout
            data = json.loads(out.decode("utf-8", "replace") or "[]")
            if isinstance(data, dict): data = [data]
            skip = ("uninstall", "kaldir", "readme", "help", "yardim", "documentation", "website")
            seen, apps = set(), []
            for a in data:
                n = norm(a.get("n"))
                if not n or any(s in n for s in skip): continue
                key = (n, bool(a.get("id")))
                if key in seen: continue
                seen.add(key)
                apps.append({"name": a["n"], "key": n, "skey": sound_key(n), "lnk": a.get("p") or "",
                             "target": a.get("t") or "", "id": a.get("id") or ""})
            self.apps = apps
            log(f"Uygulama dizini hazir: {len(apps)} uygulama bulundu")
        except Exception as e:
            log(f"Uygulama dizini taranamadi: {e}", "err")
        self.ready = True

    def score(self, q, qs, a):
        k = a["key"]
        if k == q: s = 1.0
        elif k.startswith(q + " ") or q.startswith(k + " "): s = 0.92 - abs(len(k) - len(q)) * 0.004
        elif k.startswith(q) or q.startswith(k): s = 0.88 - abs(len(k) - len(q)) * 0.005
        elif q in k.split() or q in k: s = 0.8 - abs(len(k) - len(q)) * 0.005
        else: s = difflib.SequenceMatcher(None, q, k).ratio() * 0.85
        # ses benzerligi ('klod' -> Claude): iskelet ayniysa ya da cok benziyorsa
        ks = a.get("skey") or sound_key(k)
        if qs and ks:
            r = difflib.SequenceMatcher(None, qs, ks).ratio()
            for w in ks.split():  # 'krom' -> Google Chrome ('krom' kelimesi)
                if len(w) >= 3 and w not in GENERIC:
                    r = max(r, difflib.SequenceMatcher(None, qs, w).ratio() * 0.97)
            if r >= 0.72: s = max(s, 0.92 * r)
        if a["lnk"]: s += 0.01  # kisayol: hedef exe biliniyor (kapatmada ise yarar)
        return s

    def ranked(self, query):
        q, qs = norm(query), sound_key(query)
        if not q: return []
        return sorted(((self.score(q, qs, a), a) for a in self.apps), key=lambda x: -x[0])

    def find(self, query):
        r = self.ranked(query)
        return r[0][1] if r and r[0][0] >= 0.66 else None

    def suggest(self, query, n=3):
        return [a["name"] for s, a in self.ranked(query)[:n] if s >= 0.45]

APPS = AppIndex()

def app_path_exists(exe):
    """Kayit defterindeki 'App Paths' (chrome, winword, excel, spotify...)."""
    if not exe: return False
    name = exe if exe.lower().endswith(".exe") else exe + ".exe"
    for root in (winreg.HKEY_CURRENT_USER, winreg.HKEY_LOCAL_MACHINE):
        try:
            winreg.CloseKey(winreg.OpenKey(root, "Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\" + name))
            return True
        except OSError: pass
    return False

# ------------------------------------------------------------------ Windows yardimcilari
user32 = ctypes.windll.user32
VK = {"vol_up": 0xAF, "vol_down": 0xAE, "mute": 0xAD, "play": 0xB3, "next": 0xB0, "prev": 0xB1, "stop": 0xB2,
      "win": 0x5B, "d": 0x44}

def key_tap(vk, times=1, delay=0.0):
    for _ in range(times):
        user32.keybd_event(vk, 0, 0, 0); user32.keybd_event(vk, 0, 2, 0)
        if delay: time.sleep(delay)

class KEYBDINPUT(ctypes.Structure):
    _fields_ = [("wVk", wt.WORD), ("wScan", wt.WORD), ("dwFlags", wt.DWORD), ("time", wt.DWORD),
                ("dwExtraInfo", ctypes.c_size_t)]
class _INPUTUNION(ctypes.Union):
    _fields_ = [("ki", KEYBDINPUT), ("pad", ctypes.c_byte * 32)]
class INPUT(ctypes.Structure):
    _fields_ = [("type", wt.DWORD), ("u", _INPUTUNION)]

def type_text(text):
    """Odaktaki pencereye Unicode metin yazar (Turkce karakterler dahil)."""
    for ch in text:
        if ch == "\n":
            key_tap(0x0D); continue
        b = ch.encode("utf-16-le")
        for code in (int.from_bytes(b[i:i + 2], "little") for i in range(0, len(b), 2)):  # emoji: iki birim
            down = INPUT(1, _INPUTUNION(ki=KEYBDINPUT(0, code, 0x0004, 0, 0)))
            up = INPUT(1, _INPUTUNION(ki=KEYBDINPUT(0, code, 0x0004 | 0x0002, 0, 0)))
            arr = (INPUT * 2)(down, up)
            user32.SendInput(2, arr, ctypes.sizeof(INPUT))
        time.sleep(0.004)

class SYSTEM_POWER_STATUS(ctypes.Structure):
    _fields_ = [("ACLineStatus", ctypes.c_byte), ("BatteryFlag", ctypes.c_byte), ("BatteryLifePercent", ctypes.c_byte),
                ("SystemStatusFlag", ctypes.c_byte), ("BatteryLifeTime", wt.DWORD), ("BatteryFullLifeTime", wt.DWORD)]
class MEMORYSTATUSEX(ctypes.Structure):
    _fields_ = [("dwLength", wt.DWORD), ("dwMemoryLoad", wt.DWORD), ("ullTotalPhys", ctypes.c_ulonglong),
                ("ullAvailPhys", ctypes.c_ulonglong), ("a", ctypes.c_ulonglong), ("b", ctypes.c_ulonglong),
                ("c", ctypes.c_ulonglong), ("d", ctypes.c_ulonglong), ("e", ctypes.c_ulonglong)]

def system_info():
    parts = []
    ps = SYSTEM_POWER_STATUS()
    if ctypes.windll.kernel32.GetSystemPowerStatus(ctypes.byref(ps)) and ps.BatteryLifePercent != -1 \
            and (ps.BatteryFlag & 128) == 0:
        pct = ps.BatteryLifePercent & 0xFF
        parts.append(f"şarj yüzde {pct}" + (", şarjda" if ps.ACLineStatus == 1 else ""))
    ms = MEMORYSTATUSEX(); ms.dwLength = ctypes.sizeof(ms)
    if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(ms)):
        parts.append(f"bellek kullanımı yüzde {ms.dwMemoryLoad}")
    up = ctypes.windll.kernel32.GetTickCount64() // 60000
    parts.append(f"açık kalma süresi {up // 60} saat {up % 60} dakika")
    return "Bilgisayar: " + ", ".join(parts) + "."

def running_images():
    out = subprocess.run(["tasklist", "/FO", "CSV", "/NH"], capture_output=True, creationflags=0x08000000).stdout
    names = set()
    for line in out.decode("utf-8", "replace").splitlines():
        if line.startswith('"'): names.add(line.split('","')[0].strip('"'))
    return names

def screenshot():
    folder = os.path.join(os.path.expanduser("~"), "Pictures", "JARVIS")
    os.makedirs(folder, exist_ok=True)
    path = os.path.join(folder, time.strftime("ekran_%Y%m%d_%H%M%S.png"))
    ps = ("Add-Type -AssemblyName System.Windows.Forms,System.Drawing;"
          "$b=[System.Windows.Forms.SystemInformation]::VirtualScreen;"
          "$i=New-Object System.Drawing.Bitmap $b.Width,$b.Height;"
          "$g=[System.Drawing.Graphics]::FromImage($i);$g.CopyFromScreen($b.Left,$b.Top,0,0,$i.Size);"
          f"$i.Save('{path}')")
    subprocess.run(["powershell", "-NoProfile", "-Command", ps], creationflags=0x08000000, timeout=20)
    return path

# ------------------------------------------------------------------ onay (arayuzden)
PENDING = {}  # id -> [Event, sonuc]
def ask_confirm(title, detail, timeout=25):
    cid = secrets.token_hex(4)
    ev = threading.Event()
    PENDING[cid] = [ev, False]
    BUS.emit("confirm", id=cid, title=title, detail=detail, timeout=timeout)
    ev.wait(timeout)
    ok = PENDING.pop(cid, [None, False])[1]
    BUS.emit("confirm_done", id=cid)
    return ok

# ------------------------------------------------------------------ eylemler
def act_open(arg):
    q = norm(arg)
    if q in FOLDERS:
        os.startfile(os.path.join(os.path.expanduser("~"), FOLDERS[q])); return True, f"{arg} klasörü açıldı."
    if q in ALIASES:
        os.startfile(ALIASES[q][0]); return True, f"{arg} açıldı."
    if q.startswith(("http", "www")) or ("." in q and " " not in q and len(q) > 4):
        return act_web(arg)
    a = APPS.find(arg)
    if not a:
        if not APPS.ready: return False, "Uygulama listesi daha hazırlanıyor, birkaç saniye sonra tekrar deneyin."
        exe = arg.strip().replace(" ", "")
        if exe and shutil.which(exe) or app_path_exists(exe):
            os.startfile(exe); return True, f"{arg} açıldı."
        s = APPS.suggest(arg)
        return False, f"{arg} adında bir uygulama bulamadım." + (f" Şunlardan biri mi: {', '.join(s)}?" if s else "")
    if a["lnk"]: os.startfile(a["lnk"])
    else: subprocess.Popen(["explorer.exe", "shell:AppsFolder\\" + a["id"]])
    return True, f"{a['name']} açıldı."

def act_close(arg):
    q = norm(arg)
    exes = []
    if q in ALIASES and ALIASES[q][1]: exes.append(ALIASES[q][1])
    a = APPS.find(arg)
    if a and a["target"].lower().endswith(".exe"): exes.append(os.path.basename(a["target"]))
    running = running_images()
    if not exes:  # calisan sureclerde isimle ara
        cands = {norm(n[:-4]): n for n in running if n.lower().endswith(".exe")}
        m = difflib.get_close_matches(q.replace(" ", ""), [k.replace(" ", "") for k in cands], 1, 0.6)
        if m: exes += [v for k, v in cands.items() if k.replace(" ", "") == m[0]]
    exes = [e for e in dict.fromkeys(exes) if e in running]
    if not exes: return False, f"{arg} şu an açık görünmüyor."
    for e in exes:  # /F yok: pencereye kapan mesaji gider, kaydedilmemis is varsa uygulama sorar
        subprocess.run(["taskkill", "/IM", e], capture_output=True, creationflags=0x08000000)
    return True, f"{a['name'] if a else arg} kapatıldı."

def act_web(arg):
    a = arg.strip()
    if not a: return False, "Hangi adresi açayım?"
    if " " in a or "." not in a:
        from urllib.parse import quote_plus
        url = "https://www.google.com/search?q=" + quote_plus(a)
        msg = f"{a} için arama açıldı."
    else:
        url = a if a.startswith("http") else "https://" + a
        msg = f"{a} açıldı."
    webbrowser.open(url)
    return True, msg

def act_volume(arg):
    q = norm(arg)
    if q in ("sessiz", "kapat", "mute", "sustur"): key_tap(VK["mute"]); return True, "Ses kapatıldı / açıldı."
    if q in ("artir", "ac", "yukselt", "up"): key_tap(VK["vol_up"], 5); return True, "Ses artırıldı."
    if q in ("azalt", "kis", "dusur", "down"): key_tap(VK["vol_down"], 5); return True, "Ses azaltıldı."
    try: v = max(0, min(100, int("".join(c for c in q if c.isdigit()))))
    except ValueError: return False, "Ses seviyesini anlayamadım."
    key_tap(VK["vol_down"], 50)            # her adim %2: once sifira
    key_tap(VK["vol_up"], round(v / 2))
    return True, f"Bilgisayarın sesi yüzde {v}."

def act_media(arg):
    q = norm(arg)
    vk = {"oynat": "play", "durdur": "play", "duraklat": "play", "devam": "play", "sonraki": "next",
          "ileri": "next", "onceki": "prev", "geri": "prev", "bitir": "stop"}.get(q.split()[0] if q else "oynat", "play")
    key_tap(VK[vk]); return True, {"play": "Oynat/duraklat.", "next": "Sonraki parça.", "prev": "Önceki parça.",
                                   "stop": "Durduruldu."}[vk]

def act_power(arg):
    q = norm(arg)
    if q in ("iptal", "vazgec"):
        subprocess.run(["shutdown", "/a"], capture_output=True, creationflags=0x08000000)
        return True, "Kapatma iptal edildi."
    what = {"kapat": ("/s", "kapatılacak"), "yeniden": ("/r", "yeniden başlatılacak"),
            "uyku": (None, "uyku moduna geçecek")}.get(q.split()[0] if q else "")
    if not what: return False, "Kapat, yeniden başlat ya da uyku diyebilirsiniz."
    if not ask_confirm("Güç işlemi", f"Bilgisayar {what[1]}. Onaylıyor musunuz?"):
        return False, "Onay gelmedi, işlem yapılmadı."
    if what[0]: subprocess.run(["shutdown", what[0], "/t", "15"], creationflags=0x08000000)
    else: subprocess.Popen(["rundll32.exe", "powrprof.dll,SetSuspendState", "0,1,0"])
    return True, f"Bilgisayar 15 saniye içinde {what[1]}." if what[0] else "Uyku moduna geçiliyor."

# 'acik' modda da onay istenenler: dosya silme, disk, kayit defteri silme, guc, kullanici/guvenlik ayarlari
DANGER = re.compile(r"(remove-item|\brm\b|\bdel\b|\berase\b|\brd\b|\brmdir\b|format|diskpart|clear-disk|"
                    r"initialize-disk|remove-partition|reg(\.exe)?\s+delete|remove-itemproperty|stop-computer|"
                    r"restart-computer|shutdown|bcdedit|cipher\s+/w|set-executionpolicy|net\s+user|"
                    r"set-mppreference|disable-|uninstall|remove-appxpackage|takeown|icacls)", re.I)

def act_cmd(arg):
    mode = CFG.get("serbest_komut", "onayli")
    if mode == "kapali": return False, "Serbest komut çalıştırma kapalı. Arayüzden açabilirsiniz."
    risky = DANGER.search(arg)
    if (mode == "onayli" or risky) and not ask_confirm(
            "PowerShell komutu" + (" — DİKKAT: silme/biçimlendirme/sistem değişikliği" if risky else ""), arg):
        return False, "Komut onaylanmadı."
    try:
        r = subprocess.run(["powershell", "-NoProfile", "-Command", arg], capture_output=True, timeout=30,
                           creationflags=0x08000000)
        out = (r.stdout or r.stderr).decode("utf-8", "replace").strip()
        log(f"Komut çıktısı: {out[:500]}")
        return r.returncode == 0, ("Komut çalıştı. " + out[:200]) if out else "Komut çalıştı."
    except subprocess.TimeoutExpired:
        return False, "Komut 30 saniyede bitmedi."

def act_music(arg):
    """YouTube'da arar, ilk videoyu tarayicida acar (kendiliginden calar)."""
    q = arg.strip() or "lofi müzik"
    url = "https://www.youtube.com/results?search_query=" + urllib.parse.quote_plus(q)
    try:
        req = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0", "Accept-Language": "tr-TR,tr;q=0.9"})
        html = urllib.request.urlopen(req, timeout=6).read().decode("utf-8", "replace")
        m = re.search(r'"videoId":"([\w-]{11})"', html)
        t = re.search(r'"title":\{"runs":\[\{"text":"([^"]{1,120})"', html)
    except Exception as e:
        log(f"YouTube araması olmadı: {e}", "warn"); m = t = None
    if not m:
        webbrowser.open(url); return True, f"{q} için YouTube araması açıldı."
    webbrowser.open(f"https://www.youtube.com/watch?v={m.group(1)}")
    title = t.group(1).encode().decode("unicode_escape", "ignore") if t else q
    try: title = title.encode("latin-1").decode("utf-8")
    except Exception: pass
    return True, f"Çalıyor: {title}."

KEYS = {"ctrl": 0x11, "control": 0x11, "alt": 0x12, "shift": 0x10, "win": 0x5B, "windows": 0x5B, "enter": 0x0D,
        "esc": 0x1B, "tab": 0x09, "space": 0x20, "bosluk": 0x20, "backspace": 0x08, "sil": 0x2E, "delete": 0x2E,
        "up": 0x26, "down": 0x28, "left": 0x25, "right": 0x27, "yukari": 0x26, "asagi": 0x28, "sol": 0x25,
        "sag": 0x27, "home": 0x24, "end": 0x23, "pageup": 0x21, "pagedown": 0x22, "printscreen": 0x2C}
def act_keys(arg):
    """Kisayol tusu: 'ctrl+c', 'alt+f4', 'win+d', 'enter'. Birden fazla: boslukla ayir."""
    done = []
    for combo in arg.lower().split():
        vks = []
        for k in combo.split("+"):
            k = norm(k).replace(" ", "")
            if k in KEYS: vks.append(KEYS[k])
            elif len(k) > 1 and k[0] == "f" and k[1:].isdigit(): vks.append(0x6F + int(k[1:]))
            elif len(k) == 1 and k.isalnum(): vks.append(ord(k.upper()))
            else: return False, f"'{k}' tuşunu tanımadım."
        for v in vks: user32.keybd_event(v, 0, 0, 0)
        for v in reversed(vks): user32.keybd_event(v, 0, 2, 0)
        done.append(combo); time.sleep(0.08)
    return True, "Tuşlara basıldı: " + ", ".join(done) + "."

def act_type(arg):
    time.sleep(0.3); type_text(arg); return True, "Yazdım."

ACTIONS = {
    "ac": act_open, "kapat": act_close, "web": act_web, "ses": act_volume, "medya": act_media,
    "kilitle": lambda a: (user32.LockWorkStation() or True, "Bilgisayar kilitlendi."),
    "masaustu": lambda a: (user32.keybd_event(0x5B, 0, 0, 0) or key_tap(0x44) or user32.keybd_event(0x5B, 0, 2, 0)
                           or True, "Masaüstü gösterildi."),
    "ekran": lambda a: (True, "Ekran görüntüsü kaydedildi: Resimler/JARVIS (" + os.path.basename(screenshot()) + ")."),
    "yaz": act_type, "bilgi": lambda a: (True, system_info()), "guc": act_power, "komut": act_cmd,
    "klasor": lambda a: act_open(a), "muzik": act_music, "tus": act_keys,
}
CONFIRM_VERBS = ("guc", "komut")  # kart bunlar icin daha uzun bekler

def run_action(verb, arg, source="JARVIS"):
    verb = norm(verb).replace(" ", "")
    fn = ACTIONS.get(verb)
    BUS.emit("cmd", msg=f"{source}: {verb} {arg}".strip(), verb=verb, arg=arg, source=source)
    t0 = time.time()
    if not fn:
        ok, msg = False, f"'{verb}' diye bir bilgisayar komutu yok."
    else:
        try: ok, msg = fn(arg)
        except Exception as e: ok, msg = False, f"Hata: {e}"
    ok = bool(ok)
    BUS.emit("res", msg=f"{'✓' if ok else '✗'} {msg}  ({(time.time() - t0) * 1000:.0f} ms)", ok=ok)
    return ok, msg

# ------------------------------------------------------------------ kamera fotograflari (sadece bellekte)
PHOTO_TTL = 20  # saniye: sonra bellekten silinir, diske hic yazilmaz
PHOTOS, PHOTO_LOCK = {}, threading.Lock()

def photo_add(jpg, question):
    pid = secrets.token_hex(6)
    with PHOTO_LOCK:
        PHOTOS[pid] = jpg
    threading.Timer(PHOTO_TTL, photo_drop, args=(pid,)).start()
    log(f"Kamera fotoğrafı geldi ({len(jpg) // 1024} KB) — {PHOTO_TTL} sn sonra silinecek")
    BUS.emit("photo", id=pid, q=question, kb=len(jpg) // 1024, ttl=PHOTO_TTL)

def photo_drop(pid):
    with PHOTO_LOCK:
        PHOTOS.pop(pid, None)
    BUS.emit("photo_gone", id=pid)

# ------------------------------------------------------------------ kart baglantisi (TCP)
class Device:
    def __init__(self):
        self.sock, self.lock, self.info = None, threading.Lock(), {}
        self.rtt, self.since, self.ping_t = None, None, 0
        self.jbuf = ""

    @property
    def connected(self): return self.sock is not None

    def send(self, obj):
        s = self.sock
        if not s: return False
        try:
            with self.lock: s.sendall((json.dumps(obj, ensure_ascii=False) + "\n").encode("utf-8"))
            return True
        except OSError:
            self.drop("gönderme hatası"); return False

    def drop(self, why):
        s, self.sock = self.sock, None
        if s:
            try: s.close()
            except OSError: pass
            log(f"JARVIS bağlantısı koptu ({why})", "warn")
            BUS.emit("conn", up=False, msg=f"Bağlantı koptu: {why}")

    def state(self):
        return {"connected": self.connected, "rtt": self.rtt, "info": self.info,
                "since": self.since, "host": socket.gethostname(), "ip": local_ips(),
                "port": CFG["tcp_port"], "serbest_komut": CFG["serbest_komut"], "apps": len(APPS.apps),
                "version": VERSION}

DEV = Device()

def handle_client(conn, addr):
    conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    conn.setsockopt(socket.SOL_SOCKET, socket.SO_KEEPALIVE, 1)
    conn.settimeout(4)
    f = conn.makefile("rb")
    try:
        hello = json.loads(f.readline().decode("utf-8", "replace") or "{}")
    except (OSError, ValueError):
        conn.close(); return
    if hello.get("t") != "hello" or not secrets.compare_digest(str(hello.get("token", "")), CFG["token"]):
        log(f"{addr[0]} reddedildi: anahtar (token) yanlış", "err")
        try: conn.sendall(b'{"t":"deny"}\n')
        except OSError: pass
        conn.close(); return
    if DEV.connected: DEV.drop("yeni bağlantı geldi")
    conn.settimeout(15)
    DEV.sock, DEV.info, DEV.since, DEV.rtt = conn, {"ip": addr[0], **{k: hello.get(k) for k in ("ad", "rssi", "fw")}}, \
        time.time(), None
    DEV.send({"t": "welcome", "host": socket.gethostname(), "verbs": list(ACTIONS)})
    log(f"JARVIS bağlandı: {addr[0]} (RSSI {hello.get('rssi')})")
    BUS.emit("conn", up=True, msg=f"JARVIS bağlandı ({addr[0]})", info=DEV.info)
    try:
        while DEV.sock is conn:
            line = f.readline()
            if not line: break
            try: m = json.loads(line.decode("utf-8", "replace"))
            except ValueError: continue
            t = m.get("t")
            if t == "pong":
                DEV.rtt = round((time.perf_counter() - DEV.ping_t) * 1000, 1)
                if "rssi" in m: DEV.info["rssi"] = m["rssi"]
                BUS.emit("rtt", rtt=DEV.rtt, rssi=DEV.info.get("rssi"))
            elif t == "log":
                BUS.emit("jlog", text=m.get("s", ""))
            elif t == "photo":
                n = int(m.get("n") or 0)
                if not 0 < n <= 3 * 1024 * 1024: break  # bozuk baslik: baglantiyi yeniden kur
                jpg = f.read(n)
                if len(jpg) != n: break
                photo_add(jpg, m.get("q", ""))
            elif t == "cmd":
                def work(m=m):
                    ok, msg = run_action(m.get("a", ""), m.get("arg", ""))
                    DEV.send({"t": "res", "id": m.get("id"), "ok": ok, "msg": msg})
                threading.Thread(target=work, daemon=True).start()
    except OSError as e:
        if DEV.sock is conn: DEV.drop(str(e) or "zaman aşımı")
        return
    if DEV.sock is conn: DEV.drop("kart bağlantıyı kapattı")

def tcp_server():
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    # Windows'ta SO_REUSEADDR ayni portu iki uygulamaya birden acar; tek sahip olsun
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
    for _ in range(20):
        try: srv.bind(("0.0.0.0", CFG["tcp_port"])); break
        except OSError: time.sleep(0.25)
    srv.listen(2)
    log(f"Kart için TCP {CFG['tcp_port']} dinleniyor")
    while True:
        c, a = srv.accept()
        threading.Thread(target=handle_client, args=(c, a), daemon=True).start()

def pinger():
    while True:
        time.sleep(3)
        if DEV.connected:
            DEV.ping_t = time.perf_counter()
            DEV.send({"t": "ping"})

def local_ips():
    ips = set()
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET): ips.add(info[4][0])
    except OSError: pass
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.connect(("10.255.255.255", 1)); ips.add(s.getsockname()[0]); s.close()
    except OSError: pass
    return sorted(i for i in ips if not i.startswith("127.") and not i.startswith("169.254."))

def beacon():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    msg = f"JARVIS-PC {CFG['tcp_port']} {socket.gethostname()}".encode()
    while True:
        if not DEV.connected:
            targets = {"255.255.255.255"} | {ip.rsplit(".", 1)[0] + ".255" for ip in local_ips()}
            for t in targets:
                try: s.sendto(msg, (t, CFG["udp_port"]))
                except OSError: pass
        time.sleep(2 if not DEV.connected else 5)

# ------------------------------------------------------------------ arayuz (HTTP + SSE)
MIME = {".html": "text/html; charset=utf-8", ".css": "text/css; charset=utf-8", ".js": "text/javascript; charset=utf-8",
        ".svg": "image/svg+xml", ".png": "image/png", ".ico": "image/x-icon"}

class UI(BaseHTTPRequestHandler):
    def log_message(self, *a): pass

    def _json(self, obj, code=200):
        b = json.dumps(obj, ensure_ascii=False).encode()
        self.send_response(code); self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)

    def _body(self):
        n = int(self.headers.get("Content-Length") or 0)
        try: return json.loads(self.rfile.read(n) or b"{}")
        except ValueError: return {}

    def _local_only(self):
        # Baska sitelerin tarayicidan bu arayuze istek atmasini engelle
        host = (self.headers.get("Host") or "").split(":")[0]
        origin = self.headers.get("Origin")
        if host not in ("127.0.0.1", "localhost") or (origin and not origin.startswith(
                (f"http://127.0.0.1:{CFG['ui_port']}", f"http://localhost:{CFG['ui_port']}"))):
            self.send_error(403); return False
        return True

    def do_GET(self):
        if not self._local_only(): return
        p = self.path.split("?")[0]
        if p == "/events": return self._sse()
        if p == "/api/state": return self._json(DEV.state())
        if p.startswith("/api/photo/"):
            with PHOTO_LOCK:
                jpg = PHOTOS.get(p.rsplit("/", 1)[-1])
            if not jpg: return self.send_error(404)
            self.send_response(200); self.send_header("Content-Type", "image/jpeg")
            self.send_header("Cache-Control", "no-store"); self.send_header("Content-Length", str(len(jpg)))
            self.end_headers(); self.wfile.write(jpg); return
        if p == "/": p = "/index.html"
        fp = os.path.normpath(os.path.join(WEB_DIR, p.lstrip("/")))
        if not fp.startswith(WEB_DIR) or not os.path.isfile(fp): return self.send_error(404)
        with open(fp, "rb") as f: b = f.read()
        self.send_response(200); self.send_header("Content-Type", MIME.get(os.path.splitext(fp)[1], "application/octet-stream"))
        self.send_header("Cache-Control", "no-store"); self.send_header("Content-Length", str(len(b)))
        self.end_headers(); self.wfile.write(b)

    def do_POST(self):
        if not self._local_only(): return
        d, p = self._body(), self.path
        if p == "/api/ask":
            text = (d.get("text") or "").strip()[:190]
            if not text: return self._json({"ok": False})
            ok = DEV.send({"t": "ask", "text": text})
            BUS.emit("ask", msg=f"Siz → JARVIS: {text}")
            return self._json({"ok": ok, "err": None if ok else "JARVIS bağlı değil"})
        if p == "/api/run":
            res = {}
            def work():
                res["ok"], res["msg"] = run_action(d.get("a", ""), d.get("arg", ""), source="Arayüz")
            t = threading.Thread(target=work); t.start(); t.join(35)
            return self._json(res)
        if p == "/api/confirm":
            e = PENDING.get(d.get("id"))
            if e: e[1] = bool(d.get("ok")); e[0].set()
            return self._json({"ok": bool(e)})
        if p == "/api/settings":
            if d.get("serbest_komut") in ("kapali", "onayli", "acik"):
                CFG["serbest_komut"] = d["serbest_komut"]; save_cfg(CFG)
                log(f"Serbest komut modu: {CFG['serbest_komut']}")
            return self._json(DEV.state())
        if p == "/api/quit":  # yeni surum acilinca eskisi yer acar
            self._json({"ok": True})
            log("Yeni bir JARVIS PC açıldı; bu kopya kapanıyor.")
            threading.Timer(0.3, lambda: os._exit(0)).start(); return
        if p == "/api/openlogs":
            os.startfile(LOG_DIR); return self._json({"ok": True})
        self.send_error(404)

    def _sse(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream"); self.send_header("Cache-Control", "no-store")
        self.end_headers()
        q, backlog = BUS.subscribe()
        try:
            self.wfile.write(f"data: {json.dumps({'k': 'state', **DEV.state()}, ensure_ascii=False)}\n\n".encode())
            for ev in backlog:
                self.wfile.write(f"data: {json.dumps(ev, ensure_ascii=False)}\n\n".encode())
            self.wfile.flush()
            while True:
                try: ev = q.get(timeout=15)
                except queue.Empty:
                    self.wfile.write(b": canli\n\n"); self.wfile.flush(); continue
                self.wfile.write(f"data: {json.dumps(ev, ensure_ascii=False)}\n\n".encode()); self.wfile.flush()
        except OSError:
            pass
        finally:
            BUS.unsubscribe(q)

def open_ui():
    url = f"http://127.0.0.1:{CFG['ui_port']}/"
    for exe in (os.path.expandvars(r"%ProgramFiles(x86)%\Microsoft\Edge\Application\msedge.exe"),
                os.path.expandvars(r"%ProgramFiles%\Microsoft\Edge\Application\msedge.exe")):
        if os.path.exists(exe):
            subprocess.Popen([exe, f"--app={url}", "--window-size=1320,820"]); return
    webbrowser.open(url)

def main():
    try: sys.stdout.reconfigure(encoding="utf-8")
    except Exception: pass
    log(f"JARVIS PC {VERSION} başlıyor — bilgisayar: {socket.gethostname()}, IP: {', '.join(local_ips()) or '?'}")
    class Server(ThreadingHTTPServer):
        allow_reuse_address = False  # Windows'ta ikinci kopya ayni porta binmesin
        def server_bind(self):
            self.socket.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
            super().server_bind()
    ui = None
    for attempt in range(12):
        try:
            ui = Server(("127.0.0.1", CFG["ui_port"]), UI); break
        except OSError:
            if attempt == 0:  # eski kopya calisiyor: kapanmasini iste, yerine gec
                log("Çalışan eski JARVIS PC kapatılıyor, yerine bu sürüm geçiyor…")
                try:
                    req = urllib.request.Request(f"http://127.0.0.1:{CFG['ui_port']}/api/quit", data=b"{}",
                                                 headers={"Content-Type": "application/json"})
                    urllib.request.urlopen(req, timeout=2)
                except Exception: pass
            time.sleep(0.5)
    if not ui:
        log("Arayüz portu boşalmadı; eski JARVIS PC'yi Görev Yöneticisi'nden kapatın.", "err"); return
    ui.daemon_threads = True
    for fn in (tcp_server, beacon, pinger): threading.Thread(target=fn, daemon=True).start()
    log(f"Arayüz: http://127.0.0.1:{CFG['ui_port']}/")
    if CFG.get("arayuzu_ac", True) and "--gizli" not in sys.argv: open_ui()
    try: ui.serve_forever()
    except KeyboardInterrupt: pass

if __name__ == "__main__":
    main()
