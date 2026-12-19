"""J.A.R.V.I.S. masaustu uygulamasi.

Calistirma:  python jarvis.py
"""
import asyncio
import io
import logging
import math
import queue
import sys
import threading
import time
import tkinter as tk
from tkinter import ttk

from PIL import Image, ImageTk

from config import CFG
from core import IDLE, LISTENING, SPEAKING, THINKING, Core

logging.basicConfig(level=logging.INFO, format="%(asctime)s %(name)s: %(message)s")

BG = "#04070d"
PANEL = "#0a1220"
CYAN = "#29d8ff"
CYAN_DIM = "#0f5a73"
TEXT = "#cfefff"
ORANGE = "#ffb347"
RED = "#ff5c5c"
FONT = ("Segoe UI", 10)
MONO = ("Consolas", 10)

STATE_TEXT = {IDLE: "BEKLEMEDE", LISTENING: "DİNLİYOR", THINKING: "DÜŞÜNÜYOR", SPEAKING: "KONUŞUYOR"}
STATE_COLOR = {IDLE: CYAN, LISTENING: "#7CFFB2", THINKING: ORANGE, SPEAKING: CYAN}
LINK_TEXT = {"searching": "ESP32 aranıyor…", "connecting": "Bağlanıyor…",
             "connected": "ESP32 bağlı (BLE)", "disconnected": "Bağlantı koptu",
             "bt_off": "Bluetooth kapalı", "error": "BLE hatası, tekrar deneniyor"}


class App:
    def __init__(self, root: tk.Tk):
        self.root = root
        self.events: queue.Queue = queue.Queue()
        self.state = IDLE
        self.level = 0.0
        self.t0 = time.time()
        self._photo = None

        root.title("J.A.R.V.I.S.")
        root.configure(bg=BG)
        root.geometry("1100x680")
        root.minsize(900, 560)

        # ---- asyncio arka plan dongusu
        self.loop = asyncio.new_event_loop()
        self.core = Core(lambda ev, p: self.events.put((ev, p)))
        threading.Thread(target=self._run_loop, daemon=True).start()

        self._build()
        self.root.after(30, self._tick)
        self.root.protocol("WM_DELETE_WINDOW", self._on_close)

    def _run_loop(self):
        asyncio.set_event_loop(self.loop)
        self.loop.create_task(self.core.start())
        self.loop.run_forever()

    def call(self, coro):
        return asyncio.run_coroutine_threadsafe(coro, self.loop)

    def call_soon(self, fn, *args):
        self.loop.call_soon_threadsafe(fn, *args)

    # ------------------------------------------------------------ arayuz
    def _build(self):
        style = ttk.Style()
        style.theme_use("clam")
        style.configure("J.TButton", background=PANEL, foreground=CYAN, bordercolor=CYAN_DIM,
                        focusthickness=0, padding=(10, 6), font=("Segoe UI Semibold", 10))
        style.map("J.TButton", background=[("active", "#11223a")])
        style.configure("J.TCheckbutton", background=BG, foreground=TEXT, font=FONT)
        style.configure("J.Horizontal.TScale", background=BG, troughcolor=PANEL)

        top = tk.Frame(self.root, bg=BG)
        top.pack(fill="x", padx=16, pady=(12, 0))
        tk.Label(top, text="J.A.R.V.I.S.", bg=BG, fg=CYAN,
                 font=("Segoe UI Light", 22)).pack(side="left")
        self.link_lbl = tk.Label(top, text="Başlatılıyor…", bg=BG, fg=ORANGE, font=FONT)
        self.link_lbl.pack(side="right")

        body = tk.Frame(self.root, bg=BG)
        body.pack(fill="both", expand=True, padx=16, pady=12)

        # sol: reaktor + kamera
        left = tk.Frame(body, bg=BG)
        left.pack(side="left", fill="y")
        self.canvas = tk.Canvas(left, width=360, height=360, bg=BG, highlightthickness=0)
        self.canvas.pack()
        self.state_lbl = tk.Label(left, text=STATE_TEXT[IDLE], bg=BG, fg=CYAN,
                                  font=("Segoe UI Semibold", 12))
        self.state_lbl.pack(pady=(0, 8))
        self.img_lbl = tk.Label(left, bg=PANEL, fg=CYAN_DIM, text="kamera görüntüsü",
                                width=44, height=12, font=FONT)
        self.img_lbl.pack(fill="x")

        # sag: sohbet
        right = tk.Frame(body, bg=BG)
        right.pack(side="left", fill="both", expand=True, padx=(16, 0))
        self.chat = tk.Text(right, bg=PANEL, fg=TEXT, insertbackground=CYAN, wrap="word",
                            relief="flat", font=("Segoe UI", 11), padx=12, pady=10)
        self.chat.pack(fill="both", expand=True)
        self.chat.tag_configure("user", foreground="#9fd3ff")
        self.chat.tag_configure("jarvis", foreground=CYAN, font=("Segoe UI Semibold", 11))
        self.chat.tag_configure("log", foreground="#5f7d8f", font=MONO)
        self.chat.tag_configure("tool", foreground=ORANGE, font=MONO)
        self.chat.configure(state="disabled")

        entry_row = tk.Frame(right, bg=BG)
        entry_row.pack(fill="x", pady=(8, 0))
        self.entry = tk.Entry(entry_row, bg=PANEL, fg=TEXT, insertbackground=CYAN, relief="flat",
                              font=("Segoe UI", 12))
        self.entry.pack(side="left", fill="x", expand=True, ipady=7)
        self.entry.bind("<Return>", lambda e: self._send_text())
        ttk.Button(entry_row, text="Gönder", style="J.TButton",
                   command=self._send_text).pack(side="left", padx=(8, 0))

        btns = tk.Frame(right, bg=BG)
        btns.pack(fill="x", pady=(8, 0))
        ttk.Button(btns, text="🎤 Dinle", style="J.TButton",
                   command=lambda: self.call_soon(self.core.listen)).pack(side="left")
        ttk.Button(btns, text="📷 Ne görüyorsun?", style="J.TButton",
                   command=lambda: self.call(self.core.handle_text(
                       "Kameraya bak ve ne gördüğünü kısaca anlat."))).pack(side="left", padx=6)
        ttk.Button(btns, text="⏹ Sus", style="J.TButton",
                   command=lambda: self.call(self.core.stop_speaking())).pack(side="left")
        ttk.Button(btns, text="🧹 Hafızayı sil", style="J.TButton",
                   command=lambda: self.call_soon(self.core.reset_memory)).pack(side="left", padx=6)

        opts = tk.Frame(right, bg=BG)
        opts.pack(fill="x", pady=(8, 0))
        self.wake_var = tk.BooleanVar(value=CFG.wake_word)
        ttk.Checkbutton(opts, text="\"Hey Jarvis\" ile uyan", variable=self.wake_var,
                        style="J.TCheckbutton",
                        command=lambda: self.call(self.core.set_wake(self.wake_var.get()))
                        ).pack(side="left")
        tk.Label(opts, text="Hoparlör", bg=BG, fg=TEXT, font=FONT).pack(side="left", padx=(20, 6))
        self.vol_var = tk.IntVar(value=CFG.speaker_volume)
        self.vol = ttk.Scale(opts, from_=0, to=100, variable=self.vol_var, length=160,
                             style="J.Horizontal.TScale")
        self.vol.pack(side="left")
        self.vol.bind("<ButtonRelease-1>",
                      lambda e: self.call(self.core.set_volume(int(self.vol_var.get()))))

        self._append("log", "Kısayollar: ESP32'deki BOOT düğmesine basılı tutup konuşun, "
                            "ya da 'Dinle'ye basın / yazın.")
        if not CFG.api_key:
            self._append("log", "UYARI: pc_app/.env içinde GEMINI_API_KEY tanımlı değil!")

    def _append(self, tag: str, text: str):
        self.chat.configure(state="normal")
        prefix = {"user": "Siz:  ", "jarvis": "JARVIS:  ", "log": "· ", "tool": "⚙ "}.get(tag, "")
        self.chat.insert("end", prefix + text + "\n", tag)
        if tag in ("jarvis",):
            self.chat.insert("end", "\n")
        self.chat.see("end")
        self.chat.configure(state="disabled")

    def _send_text(self):
        t = self.entry.get().strip()
        if not t:
            return
        self.entry.delete(0, "end")
        self.call(self.core.handle_text(t))

    def _show_image(self, jpeg: bytes):
        try:
            im = Image.open(io.BytesIO(jpeg))
            im.thumbnail((360, 270))
            self._photo = ImageTk.PhotoImage(im)
            self.img_lbl.configure(image=self._photo, text="", width=im.width, height=im.height)
        except Exception as e:  # noqa: BLE001
            self._append("log", f"Görüntü gösterilemedi: {e}")

    # ------------------------------------------------------------ olay dongusu
    def _tick(self):
        try:
            while True:
                ev, p = self.events.get_nowait()
                if ev == "state":
                    self.state = p
                    self.state_lbl.configure(text=STATE_TEXT.get(p, p), fg=STATE_COLOR.get(p, CYAN))
                elif ev == "link":
                    self.link_lbl.configure(text=LINK_TEXT.get(p, p),
                                            fg=CYAN if p == "connected" else ORANGE)
                elif ev == "level":
                    self.level = max(self.level, float(p))
                elif ev == "image":
                    self._show_image(p)
                elif ev == "wake":
                    self.wake_var.set(bool(p))
                elif ev == "volume":
                    self.vol_var.set(int(p))
                elif ev in ("user", "jarvis", "log", "tool"):
                    self._append(ev, str(p))
        except queue.Empty:
            pass
        self._draw()
        self.root.after(33, self._tick)

    def _draw(self):
        c = self.canvas
        c.delete("all")
        cx, cy = 180, 180
        t = time.time() - self.t0
        col = STATE_COLOR.get(self.state, CYAN)
        speed = {IDLE: 0.4, LISTENING: 1.2, THINKING: 3.0, SPEAKING: 1.0}.get(self.state, 0.5)
        pulse = 0.0
        if self.state == SPEAKING:
            pulse = 0.5 + 0.5 * math.sin(t * 9) * math.sin(t * 3.1)
        elif self.state == LISTENING:
            pulse = self.level
        self.level *= 0.85

        # dis halkalar
        for i, (r, ext, w) in enumerate(((160, 70, 3), (140, 110, 2), (122, 40, 4))):
            base = (t * speed * (60 if i % 2 == 0 else -45)) % 360
            for k in range(3):
                c.create_arc(cx - r, cy - r, cx + r, cy + r, start=base + k * 120, extent=ext,
                             style="arc", outline=col if i != 1 else CYAN_DIM, width=w)
        # cizgiler (tick)
        for k in range(48):
            a = math.radians(k * 7.5 + t * speed * 10)
            r1, r2 = 100, 108 if k % 4 else 114
            c.create_line(cx + r1 * math.cos(a), cy + r1 * math.sin(a),
                          cx + r2 * math.cos(a), cy + r2 * math.sin(a), fill=CYAN_DIM, width=2)
        # cekirdek
        core_r = 58 + 16 * pulse
        for k, alpha_col in enumerate(("#062534", "#0b3d55", "#13668a", col)):
            rr = core_r - k * 12
            if rr > 4:
                c.create_oval(cx - rr, cy - rr, cx + rr, cy + rr, outline=alpha_col,
                              width=3 if k == 3 else 2, fill=BG if k < 3 else "")
        c.create_oval(cx - 18, cy - 18, cx + 18, cy + 18, fill=col, outline="")

    def _on_close(self):
        fut = self.call(self.core.link.close())
        try:
            fut.result(timeout=2)
        except Exception:  # noqa: BLE001
            pass
        self.loop.call_soon_threadsafe(self.loop.stop)
        self.root.destroy()


def main():
    if sys.platform == "win32":
        try:
            import ctypes
            ctypes.windll.shcore.SetProcessDpiAwareness(1)
        except Exception:  # noqa: BLE001
            pass
    root = tk.Tk()
    App(root)
    root.mainloop()


if __name__ == "__main__":
    main()
