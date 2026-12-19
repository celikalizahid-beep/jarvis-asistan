"""Gemini ile konusan 'beyin': ses/yazi/fotograf alir, arac (tool) cagirir, cevap uretir."""
import datetime
import logging
from typing import Awaitable, Callable

from google import genai
from google.genai import types

from config import CFG

log = logging.getLogger("brain")

SYSTEM_PROMPT = f"""Sen J.A.R.V.I.S.'sin: kullanıcının kişisel yapay zekâ asistanı.
Kişilik: sakin, son derece zeki, kibar, sadık; ince ve kuru bir İngiliz uşağı esprisi var.
Kullanıcıya "{CFG.user_title}" diye hitap et.

Kurallar:
- Cevapların hoparlörden SESLİ okunacak. Kısa konuş: çoğunlukla 1-3 cümle.
  Kullanıcı açıkça detay isterse daha uzun anlatabilirsin.
- Markdown, madde işareti, emoji, tablo, kod bloğu ya da URL yazma.
  Sayıları, birimleri ve kısaltmaları okunduğu gibi yaz (ör. "yüzde on", "saat on dört otuz").
- Kullanıcı hangi dilde konuşursa o dilde cevap ver; varsayılan Türkçe.
- Kullanıcının sesi bir ses kaydı olarak gelir. Kayıt boş, anlamsız ya da sadece gürültüyse
  kısaca tekrar etmesini rica et.
- Görsel bir şey sorulduğunda ("ne görüyorsun", "bu ne", "şuna bak", "kaç parmak") take_photo aracını kullan.
  Fotoğraf, kullanıcının masasındaki kameradan gelir; gördüğünü doğal bir dille anlat.
- Bir siteyi açması, müzik/medya kontrolü, saat-tarih gibi istekler için araçları kullan.
- Bilmediğin şeyi uydurma; emin değilsen söyle.
"""

TOOLS = types.Tool(function_declarations=[
    types.FunctionDeclaration(
        name="take_photo",
        description="ESP32 üzerindeki kameradan anlık fotoğraf çeker. Kullanıcı bir şeye bakmanı, "
                    "görmeni ya da tanımlamanı istediğinde kullan.",
        parameters_json_schema={"type": "object", "properties": {}},
    ),
    types.FunctionDeclaration(
        name="open_website",
        description="Bilgisayarda varsayılan tarayıcıda bir web sitesi açar.",
        parameters_json_schema={
            "type": "object",
            "properties": {"url": {"type": "string", "description": "Tam adres, ör. https://youtube.com"}},
            "required": ["url"],
        },
    ),
    types.FunctionDeclaration(
        name="search_web",
        description="Tarayıcıda Google araması açar (kullanıcı 'internette ara' derse).",
        parameters_json_schema={
            "type": "object",
            "properties": {"query": {"type": "string"}},
            "required": ["query"],
        },
    ),
    types.FunctionDeclaration(
        name="open_application",
        description="Bilgisayarda bir uygulama açar. Desteklenenler: notepad, calculator, "
                    "explorer, chrome, edge, spotify, settings, task_manager, paint, cmd.",
        parameters_json_schema={
            "type": "object",
            "properties": {"name": {"type": "string"}},
            "required": ["name"],
        },
    ),
    types.FunctionDeclaration(
        name="media_control",
        description="Bilgisayardaki medya/ses kontrolü.",
        parameters_json_schema={
            "type": "object",
            "properties": {"action": {"type": "string", "enum": [
                "play_pause", "next", "previous", "volume_up", "volume_down", "mute"]}},
            "required": ["action"],
        },
    ),
    types.FunctionDeclaration(
        name="set_speaker_volume",
        description="JARVIS'in kendi hoparlörünün ses seviyesini ayarlar (0-100).",
        parameters_json_schema={
            "type": "object",
            "properties": {"level": {"type": "integer", "minimum": 0, "maximum": 100}},
            "required": ["level"],
        },
    ),
    types.FunctionDeclaration(
        name="get_datetime",
        description="Şu anki tarih ve saati döndürür.",
        parameters_json_schema={"type": "object", "properties": {}},
    ),
])

# Arac calistirici: (isim, argumanlar) -> (sonuc sozlugu, ek parcalar [or. fotograf])
ToolRunner = Callable[[str, dict], Awaitable[tuple[dict, list[types.Part]]]]


class Brain:
    def __init__(self, tool_runner: ToolRunner):
        if not CFG.api_key:
            raise RuntimeError("GEMINI_API_KEY boş. pc_app/.env dosyasına anahtarınızı yazın.")
        self.client = genai.Client(api_key=CFG.api_key)
        self.run_tool = tool_runner
        self.thinking = CFG.thinking_level or None
        self.reset()

    def _config(self) -> types.GenerateContentConfig:
        cfg = types.GenerateContentConfig(
            system_instruction=SYSTEM_PROMPT,
            tools=[TOOLS],
            automatic_function_calling=types.AutomaticFunctionCallingConfig(disable=True),
        )
        if self.thinking:
            cfg.thinking_config = types.ThinkingConfig(thinking_level=self.thinking)
        return cfg

    def reset(self):
        self.chat = self.client.aio.chats.create(model=CFG.model, config=self._config())

    async def _send(self, parts):
        try:
            return await self.chat.send_message(parts)
        except Exception as e:  # noqa: BLE001
            # Bazi modeller thinking_level desteklemez -> ayarsiz tekrar dene
            if self.thinking and "think" in str(e).lower():
                log.warning("thinking_level desteklenmiyor, kapatiliyor: %s", e)
                self.thinking = None
                history = self.chat.get_history()
                self.chat = self.client.aio.chats.create(
                    model=CFG.model, config=self._config(), history=history)
                return await self.chat.send_message(parts)
            raise

    async def ask(self, text: str | None = None, wav: bytes | None = None,
                  on_tool: Callable[[str, dict], None] | None = None) -> str:
        parts: list = []
        if wav:
            parts.append(types.Part.from_bytes(data=wav, mime_type="audio/wav"))
            parts.append(types.Part.from_text(text="(Kullanıcının sesli mesajı yukarıda.)"))
        if text:
            parts.append(types.Part.from_text(text=text))

        resp = await self._send(parts)
        for _ in range(5):  # en fazla 5 arac turu
            calls = resp.function_calls or []
            if not calls:
                break
            reply_parts: list = []
            extra: list = []
            for fc in calls:
                args = dict(fc.args or {})
                if on_tool:
                    on_tool(fc.name, args)
                try:
                    result, more = await self.run_tool(fc.name, args)
                except Exception as e:  # noqa: BLE001
                    result, more = {"error": str(e)}, []
                reply_parts.append(types.Part.from_function_response(
                    name=fc.name, response=result, id=fc.id))
                extra.extend(more)
            resp = await self._send(reply_parts + extra)
        return (resp.text or "").strip() or "Üzgünüm efendim, bir cevap oluşturamadım."

    async def transcribe(self, wav: bytes) -> str:
        """Ekranda gostermek icin kullanicinin ne dedigini yaziya doker."""
        resp = await self.client.aio.models.generate_content(
            model=CFG.model,
            contents=[types.Part.from_bytes(data=wav, mime_type="audio/wav"),
                      "Bu kayıtta söylenenleri olduğu gibi yazıya dök. Sadece metni yaz. "
                      "Konuşma yoksa sadece ... yaz."],
        )
        return (resp.text or "").strip()


def now_text() -> dict:
    n = datetime.datetime.now()
    gunler = ["Pazartesi", "Salı", "Çarşamba", "Perşembe", "Cuma", "Cumartesi", "Pazar"]
    return {"date": n.strftime("%d.%m.%Y"), "weekday": gunler[n.weekday()], "time": n.strftime("%H:%M")}
