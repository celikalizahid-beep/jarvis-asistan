"""JARVIS'in bilgisayarda yapabildigi isler (guvenli, sinirli liste)."""
import ctypes
import os
import subprocess
import sys
import urllib.parse
import webbrowser

APPS = {
    "notepad": ["notepad.exe"],
    "not defteri": ["notepad.exe"],
    "calculator": ["calc.exe"],
    "hesap makinesi": ["calc.exe"],
    "explorer": ["explorer.exe"],
    "dosya gezgini": ["explorer.exe"],
    "paint": ["mspaint.exe"],
    "cmd": ["cmd.exe", "/c", "start", "cmd.exe"],
    "task_manager": ["taskmgr.exe"],
    "görev yöneticisi": ["taskmgr.exe"],
    "settings": ["cmd.exe", "/c", "start", "ms-settings:"],
    "ayarlar": ["cmd.exe", "/c", "start", "ms-settings:"],
    "chrome": ["cmd.exe", "/c", "start", "chrome"],
    "edge": ["cmd.exe", "/c", "start", "msedge"],
    "spotify": ["cmd.exe", "/c", "start", "spotify:"],
}

_VK = {
    "play_pause": 0xB3, "next": 0xB0, "previous": 0xB1,
    "volume_up": 0xAF, "volume_down": 0xAE, "mute": 0xAD,
}


def open_website(url: str) -> dict:
    if not url.startswith(("http://", "https://")):
        url = "https://" + url
    webbrowser.open(url)
    return {"ok": True, "opened": url}


def search_web(query: str) -> dict:
    url = "https://www.google.com/search?q=" + urllib.parse.quote_plus(query)
    webbrowser.open(url)
    return {"ok": True, "query": query}


def open_application(name: str) -> dict:
    cmd = APPS.get(name.strip().lower())
    if not cmd:
        return {"ok": False, "error": f"'{name}' desteklenmiyor", "supported": sorted(APPS)}
    subprocess.Popen(cmd, shell=False, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    return {"ok": True, "opened": name}


def media_control(action: str) -> dict:
    vk = _VK.get(action)
    if vk is None:
        return {"ok": False, "error": "bilinmeyen işlem"}
    if sys.platform != "win32":
        return {"ok": False, "error": "yalnızca Windows"}
    repeat = 5 if action.startswith("volume_") else 1
    for _ in range(repeat):
        ctypes.windll.user32.keybd_event(vk, 0, 0, 0)
        ctypes.windll.user32.keybd_event(vk, 0, 2, 0)
    return {"ok": True, "action": action}


if os.name != "nt":  # pragma: no cover
    APPS.clear()
