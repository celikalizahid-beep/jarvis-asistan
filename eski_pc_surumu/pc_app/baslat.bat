@echo off
chcp 65001 >nul
cd /d "%~dp0"
if not exist .venv (
  echo [JARVIS] Sanal ortam olusturuluyor...
  py -3 -m venv .venv || python -m venv .venv
  .venv\Scripts\python -m pip install --upgrade pip
  .venv\Scripts\python -m pip install -r requirements.txt
)
if not exist .env (
  copy .env.example .env >nul
  echo [JARVIS] .env olusturuldu. Icine GEMINI_API_KEY yazip tekrar calistirin.
  notepad .env
  exit /b
)
.venv\Scripts\python jarvis.py
