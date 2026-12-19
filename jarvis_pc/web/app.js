"use strict";
const $ = id => document.getElementById(id);
const S = { connected: false, since: null, rtts: [], mode: "ask", pending: [], jbuf: "", modalTimer: null };

// ---------------------------------------------------------------- saat
setInterval(() => {
  const d = new Date();
  $("clock").textContent = d.toLocaleTimeString("tr-TR", { hour: "2-digit", minute: "2-digit" });
  if (S.connected && S.since) $("kvUp").textContent = dur(Date.now() / 1000 - S.since);
}, 1000);
const dur = s => { s = Math.max(0, s | 0); const h = s / 3600 | 0, m = (s % 3600) / 60 | 0;
  return h ? `${h} sa ${m} dk` : m ? `${m} dk ${s % 60} sn` : `${s} sn`; };
const hhmm = ts => new Date(ts * 1000).toLocaleTimeString("tr-TR", { hour: "2-digit", minute: "2-digit", second: "2-digit" });

// ---------------------------------------------------------------- durum
function setState(st) {
  S.connected = !!st.connected; S.since = st.since;
  document.body.classList.toggle("up", S.connected);
  document.body.classList.toggle("down", !S.connected);
  $("statBig").textContent = S.connected ? "ÇEVRİMİÇİ" : "BEKLENİYOR";
  $("statSmall").textContent = S.connected ? "JARVIS bilgisayara bağlı" : "Kart aranıyor…";
  if (st.info) {
    $("kvDev").textContent = st.info.ip || "—";
    if (st.info.rssi != null) $("kvRssi").textContent = rssiText(st.info.rssi);
  }
  if (!S.connected) { $("kvDev").textContent = "—"; $("kvUp").textContent = "—"; $("kvRtt").textContent = "—"; }
  if (st.host) $("kvHost").textContent = `${st.host} · ${(st.ip || []).join(", ")}`;
  if (st.apps != null) $("kvApps").textContent = st.apps ? `${st.apps} uygulama` : "taranıyor…";
  if (st.port) $("kvPort").textContent = st.port;
  if (st.serbest_komut) segSet("segCmd", st.serbest_komut);
  if (st.rtt != null) addRtt(st.rtt);
  chip();
}
const rssiText = r => `${r} dBm · ${r > -55 ? "çok iyi" : r > -67 ? "iyi" : r > -75 ? "orta" : "zayıf"}`;
function chip() {
  const last = S.rtts[S.rtts.length - 1];
  $("chipText").textContent = S.connected ? `Bağlı${last != null ? " · " + last + " ms" : ""}` : "Bağlantı bekleniyor";
}
function addRtt(v) {
  S.rtts.push(v); if (S.rtts.length > 60) S.rtts.shift();
  $("kvRtt").textContent = `${v} ms`;
  drawSpark(); chip();
}
function drawSpark() {
  const c = $("spark"), g = c.getContext("2d"), dpr = window.devicePixelRatio || 1;
  const w = c.clientWidth, h = c.clientHeight;
  if (c.width !== w * dpr) { c.width = w * dpr; c.height = h * dpr; }
  g.setTransform(dpr, 0, 0, dpr, 0, 0); g.clearRect(0, 0, w, h);
  const a = S.rtts; if (a.length < 2) return;
  const max = Math.max(50, ...a) * 1.15;
  g.beginPath();
  a.forEach((v, i) => { const x = i / 59 * w, y = h - 4 - v / max * (h - 10); i ? g.lineTo(x, y) : g.moveTo(x, y); });
  g.strokeStyle = "#2ee6ff"; g.lineWidth = 1.6; g.shadowColor = "#2ee6ff"; g.shadowBlur = 6; g.stroke();
  g.lineTo((a.length - 1) / 59 * w, h); g.lineTo(0, h); g.closePath();
  g.shadowBlur = 0; g.fillStyle = "rgba(46,230,255,.08)"; g.fill();
  g.fillStyle = "#7fa6b5"; g.font = "10px Cascadia Mono, Consolas"; g.fillText("gecikme (ms)", 2, 10);
}

// ---------------------------------------------------------------- log paneli
const logEl = $("log");
function logLine(text, src, lv = "", ts = Date.now() / 1000) {
  const s = document.createElement("span");
  s.className = `l src-${src}` + (lv ? ` lv-${lv}` : "");
  const t = document.createElement("span"); t.className = "t"; t.textContent = hhmm(ts);
  s.append(t, document.createTextNode(text));
  if (/^(SIZ|JARVIS)\s*:/.test(text) || /^EYLEM/.test(text)) s.classList.add("hl");
  if (!lv && /(!!|hata|BASARISIZ|basarisiz|baslatilamadi|reddedildi)/i.test(text)) s.classList.add("lv-err");
  logEl.append(s);
  while (logEl.childElementCount > 3000) logEl.firstChild.remove();
  if ($("follow").checked) logEl.scrollTop = logEl.scrollHeight;
}
$("tabs").onclick = e => {
  const b = e.target.closest("button"); if (!b) return;
  [...$("tabs").children].forEach(x => x.classList.toggle("on", x === b));
  logEl.className = "log" + (b.dataset.f === "all" ? "" : " f-" + b.dataset.f);
};
$("btnClear").onclick = () => logEl.textContent = "";
$("btnFolder").onclick = () => post("/api/openlogs", {});

// ---------------------------------------------------------------- konusma akisi
const feed = $("feed");
function bubble(cls, who, text, ts = Date.now() / 1000) {
  $("feedEmpty")?.remove();
  const d = document.createElement("div");
  d.className = "msg " + cls;
  if (cls === "cmd" || cls.startsWith("cmd ")) {
    d.innerHTML = `<span class="st">…</span><span class="tx"></span><time>${hhmm(ts)}</time>`;
    d.querySelector(".tx").textContent = text;
  } else {
    d.innerHTML = `<span class="who"></span><span class="tx"></span><time>${hhmm(ts)}</time>`;
    d.querySelector(".who").textContent = who; d.querySelector(".tx").textContent = text;
  }
  feed.append(d);
  while (feed.childElementCount > 200) feed.firstChild.remove();
  feed.scrollTop = feed.scrollHeight;
  return d;
}
function jarvisLog(chunk, ts) {
  S.jbuf += chunk;
  const lines = S.jbuf.split("\n"); S.jbuf = lines.pop();
  for (const raw of lines) {
    const ln = raw.replace(/\r$/, ""); if (!ln.trim()) continue;
    logLine(ln, "jarvis", "", ts);
    let m;
    if ((m = ln.match(/^SIZ\s*:\s*(.*)/))) bubble("user", "Siz", m[1], ts);
    else if ((m = ln.match(/^JARVIS\s*:\s*(.*)/)) && m[1].trim()) bubble("jarvis", "JARVIS", m[1], ts);
  }
}

// ---------------------------------------------------------------- canli olaylar (SSE)
let busyTimer;
function busy() { document.body.classList.add("busy"); clearTimeout(busyTimer);
  busyTimer = setTimeout(() => document.body.classList.remove("busy"), 1500); }

function connect() {
  const es = new EventSource("/events");
  es.onmessage = e => {
    const ev = JSON.parse(e.data);
    switch (ev.k) {
      case "state": setState(ev); break;
      case "conn": logLine(ev.msg, "pc", ev.up ? "" : "warn", ev.ts);
        fetch("/api/state").then(r => r.json()).then(setState); break;
      case "rtt": addRtt(ev.rtt); if (ev.rssi != null) $("kvRssi").textContent = rssiText(ev.rssi); break;
      case "log": logLine(ev.msg, "pc", ev.level === "info" ? "" : ev.level, ev.ts); break;
      case "jlog": jarvisLog(ev.text || "", ev.ts); break;
      case "ask": logLine(ev.msg, "pc", "", ev.ts); break;
      case "cmd": busy(); logLine("▶ " + ev.msg, "pc", "", ev.ts);
        S.pending.push(bubble("cmd wait", "", ev.msg, ev.ts)); break;
      case "res": {
        logLine(ev.msg, "pc", ev.ok ? "" : "err", ev.ts);
        const d = S.pending.shift();
        if (d) { d.className = "msg cmd " + (ev.ok ? "ok" : "bad");
          d.querySelector(".st").textContent = ev.ok ? "TAMAM" : "HATA";
          d.querySelector(".tx").textContent += "  →  " + ev.msg.replace(/^[✓✗]\s*/, ""); }
        break; }
      case "confirm": showConfirm(ev); break;
      case "photo": showPhoto(ev); logLine(`Kamera fotoğrafı geldi (${ev.kb} KB)`, "pc", "", ev.ts); break;
      case "photo_gone": goPhoto(ev.id); break;
      case "confirm_done": if ($("modal").dataset.id === ev.id) hideConfirm(); break;
    }
  };
  es.onerror = () => { document.body.classList.remove("up"); document.body.classList.add("down");
    $("chipText").textContent = "Uygulama kapalı mı? Yeniden deneniyor…"; };
  es.onopen = () => fetch("/api/state").then(r => r.json()).then(setState);
}
connect();

// ---------------------------------------------------------------- komutlar
const post = (url, body) => fetch(url, { method: "POST", headers: { "Content-Type": "application/json" },
  body: JSON.stringify(body) }).then(r => r.json());

document.querySelector(".qgrid").onclick = e => {
  const b = e.target.closest("button"); if (!b) return;
  if (b.dataset.ask) {
    post("/api/ask", { text: b.dataset.ask }).then(r => {
      if (!r.ok) logLine("JARVIS bağlı değil, kameraya bakılamadı.", "pc", "err"); });
    return;
  }
  post("/api/run", { a: b.dataset.a, arg: b.dataset.arg });
};

// ---------------------------------------------------------------- kamera fotografi (20 sn gorunur, sonra silinir)
function showPhoto(ev) {
  $("feedEmpty")?.remove();
  const d = document.createElement("div");
  d.className = "msg photo"; d.id = "ph-" + ev.id;
  d.innerHTML = `<span class="who">Kamera</span><span class="tx"></span><img alt="Kamera görüntüsü">
    <div class="bar"><i></i></div><time>${hhmm(ev.ts)}</time>`;
  d.querySelector(".tx").textContent = (ev.q ? "“" + ev.q + "” · " : "") + ev.kb + " KB · " + ev.ttl + " sn sonra silinir";
  const img = d.querySelector("img");
  img.src = "/api/photo/" + ev.id;
  img.onclick = () => { const lb = document.createElement("div"); lb.className = "lightbox";
    lb.innerHTML = `<img src="${img.src}">`; lb.onclick = () => lb.remove(); document.body.append(lb); };
  feed.append(d); feed.scrollTop = feed.scrollHeight;
  const bar = d.querySelector(".bar i"), t0 = Date.now(), total = ev.ttl * 1000;
  const tick = setInterval(() => { const left = 1 - (Date.now() - t0) / total;
    bar.style.width = Math.max(0, left * 100) + "%"; if (left <= 0) { clearInterval(tick); goPhoto(ev.id); } }, 200);
}
function goPhoto(id) {
  const d = $("ph-" + id); if (!d || d.classList.contains("gone")) return;
  d.classList.add("gone");
  const img = d.querySelector("img"); img.removeAttribute("src");
  d.querySelector(".tx").textContent = "Fotoğraf silindi.";
  document.querySelector(".lightbox")?.remove();
}
function segSet(id, v) { [...$(id).children].forEach(x => x.classList.toggle("on", x.dataset.v === v)); }
$("segCmd").onclick = e => { const b = e.target.closest("button"); if (!b) return;
  segSet("segCmd", b.dataset.v); post("/api/settings", { serbest_komut: b.dataset.v }); };
$("segMode").onclick = e => { const b = e.target.closest("button"); if (!b) return;
  S.mode = b.dataset.v; segSet("segMode", S.mode);
  $("input").placeholder = S.mode === "ask" ? "JARVIS'e bir şey sorun…" : "ör. ac spotify · web youtube.com · ses 30 · komut Get-Date";
  $("input").focus(); };
$("composer").onsubmit = async e => {
  e.preventDefault();
  const v = $("input").value.trim(); if (!v) return;
  $("input").value = "";
  if (S.mode === "ask") {
    const r = await post("/api/ask", { text: v });
    if (!r.ok) logLine("JARVIS bağlı değil, soru gönderilemedi.", "pc", "err");
  } else {
    const sp = v.indexOf(" ");
    post("/api/run", { a: sp < 0 ? v : v.slice(0, sp), arg: sp < 0 ? "" : v.slice(sp + 1) });
  }
};

// ---------------------------------------------------------------- onay penceresi
function showConfirm(ev) {
  const m = $("modal"); m.dataset.id = ev.id; m.hidden = false;
  $("mTitle").textContent = ev.title; $("mDetail").textContent = ev.detail;
  const bar = $("mBar"), t0 = Date.now(), total = (ev.timeout || 25) * 1000;
  clearInterval(S.modalTimer);
  S.modalTimer = setInterval(() => { const left = 1 - (Date.now() - t0) / total;
    bar.style.width = Math.max(0, left * 100) + "%"; if (left <= 0) hideConfirm(); }, 100);
  try { new Audio("data:audio/wav;base64,UklGRiQAAABXQVZFZm10IBAAAAABAAEAQB8AAEAfAAABAAgAZGF0YQAAAAA=").play(); } catch (_) {}
  window.focus();
}
function hideConfirm() { $("modal").hidden = true; clearInterval(S.modalTimer); }
function answer(ok) { post("/api/confirm", { id: $("modal").dataset.id, ok }); hideConfirm(); }
$("mYes").onclick = () => answer(true);
$("mNo").onclick = () => answer(false);
addEventListener("keydown", e => { if ($("modal").hidden) return;
  if (e.key === "Escape") answer(false); });
addEventListener("resize", drawSpark);
