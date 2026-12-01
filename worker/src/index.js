// «Ақылды мини-ферма» — облако: Telegram-бот на казахском + ИИ-талдау фото и датчиков.
// Ноутбук (программа AkyldyFerma) раз в 5 с присылает показания и забирает команды из бота.
// Cloudflare Worker + один Durable Object. ИИ: Gemini (если задан ключ), иначе Workers AI (без ключа).

import { DurableObject } from "cloudflare:workers";

const ONLINE_MS = 25000;            // нет синхронизации дольше — ферма «не в сети»
const CMD_TTL_MS = 90000;           // старые команды из бота не выполняем
const GEMINI_MODEL = "gemini-flash-latest";
const CF_MODEL = "@cf/meta/llama-4-scout-17b-16e-instruct";
const CF_VISION_BACKUP = "@cf/meta/llama-3.2-11b-vision-instruct";

const BTN = {
  status: "📊 Көрсеткіштер", photo: "📷 Сурет + ИИ",
  water: "💧 Суару", check: "🔍 Тексеру",
  sort: "🍅 Сұрыптау", auto: "🤖 Авто",
  stop: "⛔ Тоқта", help: "❓ Көмек",
};
const KEYBOARD = {
  keyboard: [
    [{ text: BTN.status }, { text: BTN.photo }],
    [{ text: BTN.water }, { text: BTN.check }],
    [{ text: BTN.sort }, { text: BTN.auto }],
    [{ text: BTN.stop }, { text: BTN.help }],
  ],
  resize_keyboard: true, is_persistent: true,
};
const RUN = { [BTN.check]: 1, [BTN.water]: 2, [BTN.sort]: 4, [BTN.auto]: 5, "/check": 1, "/water": 2, "/sort": 4, "/auto": 5 };
const RUN_TXT = { 1: "🔍 Тексеру", 2: "💧 Суару", 4: "🍅 Сұрыптау", 5: "🤖 Авто" };

// ───────────────────────── Durable Object ─────────────────────────
export class Hub extends DurableObject {
  constructor(ctx, env) {
    super(ctx, env);
    ctx.blockConcurrencyWhile(async () => {
      this.chats = (await ctx.storage.get("chats")) || [];
      this.pin = (await ctx.storage.get("pin")) || null;
      this.queueList = (await ctx.storage.get("queue")) || [];
      this.seq = (await ctx.storage.get("seq")) || 0;
      this.last = (await ctx.storage.get("last")) || null;
      this.bot = (await ctx.storage.get("bot")) || null;
      this.lastSaveAt = 0;
    });
  }
  async ensurePin() {
    if (!this.pin) {
      this.pin = String(1000 + Math.floor(Math.random() * 9000));
      await this.ctx.storage.put("pin", this.pin);
    }
    return this.pin;
  }
  async newPin() {            // новый арендатор: новый PIN, старые телефоны отключаются
    this.pin = null; this.chats = []; await this.ctx.storage.put("chats", []);
    return this.ensurePin();
  }
  async setBot(b) { this.bot = b; await this.ctx.storage.put("bot", b); }
  async pair(chat, code) {
    await this.ensurePin();
    if (String(code).trim() !== this.pin) return false;
    if (!this.chats.includes(chat)) { this.chats.push(chat); await this.ctx.storage.put("chats", this.chats); }
    return true;
  }
  async unpair(chat) {
    this.chats = this.chats.filter((c) => c !== chat);
    await this.ctx.storage.put("chats", this.chats);
  }
  async push(c, chat) {
    const now = Date.now();
    if (c === "!") this.queueList = [];                  // «Тоқта» отменяет всё, что ещё не выполнено
    this.queueList = this.queueList.filter((q) => now - q.at < CMD_TTL_MS && !(q.c === c && q.chat === chat));
    this.queueList.push({ id: ++this.seq, c, chat, at: now });
    await this.ctx.storage.put({ queue: this.queueList, seq: this.seq });
  }
  async sync(d) {
    const now = Date.now();
    this.last = { d, ts: now };
    if (now - this.lastSaveAt > 60000) { this.lastSaveAt = now; await this.ctx.storage.put("last", this.last); }
    const cmds = this.queueList.filter((q) => now - q.at < CMD_TTL_MS);
    if (this.queueList.length) { this.queueList = []; await this.ctx.storage.put("queue", []); }
    await this.ensurePin();
    return { cmds, pin: this.pin, chats: this.chats.length, bot: this.bot };
  }
  async getState() { return { last: this.last, chats: this.chats, pin: this.pin, bot: this.bot }; }
}
const hub = (env) => env.HUB.get(env.HUB.idFromName("minifarm"));

// ───────────────────────── Telegram ─────────────────────────
const tgApi = (env) => `https://api.telegram.org/bot${env.TG_TOKEN}`;
async function tg(env, method, payload) {
  if (!env.TG_TOKEN) return {};
  const r = await fetch(`${tgApi(env)}/${method}`, { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify(payload) });
  const j = await r.json().catch(() => ({}));
  if (!r.ok) console.log("TG error", method, r.status, JSON.stringify(j));
  return j;
}
const say = (env, chat, text, extra = {}) => tg(env, "sendMessage", { chat_id: chat, text: String(text).slice(0, 4000), reply_markup: KEYBOARD, ...extra });
async function broadcast(env, text) {
  const { chats } = await hub(env).getState();
  await Promise.all(chats.map((c) => say(env, c, text)));
}
async function sendPhoto(env, chat, bytes, caption) {
  const fd = new FormData();
  fd.append("chat_id", String(chat));
  fd.append("caption", caption.slice(0, 1020));
  fd.append("reply_markup", JSON.stringify(KEYBOARD));
  fd.append("photo", new Blob([bytes], { type: "image/jpeg" }), "ferma.jpg");
  const r = await fetch(`${tgApi(env)}/sendPhoto`, { method: "POST", body: fd });
  if (!r.ok) console.log("sendPhoto", r.status, await r.text());
}
async function sha256hex(s) {
  const b = await crypto.subtle.digest("SHA-256", new TextEncoder().encode(s));
  return [...new Uint8Array(b)].map((x) => x.toString(16).padStart(2, "0")).join("");
}
const b64ToBytes = (s) => Uint8Array.from(atob(s), (c) => c.charCodeAt(0));

function ago(ms) {
  const s = Math.round(ms / 1000);
  if (s < 60) return `${s} сек бұрын`;
  const m = Math.round(s / 60);
  return m < 60 ? `${m} мин бұрын` : `${Math.round(m / 60)} сағ бұрын`;
}
const online = (last) => last && Date.now() - last.ts < ONLINE_MS;
const OFFLINE = "⚠️ Ферма қазір желіде емес. Ноутбукта «Ақылды ферма» бағдарламасы ашық тұрып, интернет қосулы болуы керек.";

function sensorLines(d) {
  if (!d) return ["Датчик мәліметі жоқ"];
  const L = [];
  if (d.mp != null && d.mp >= 0) L.push(`🌱 Топырақ ылғалдылығы: ${d.mp}%${d.dry ? (d.mp < d.dry ? " (құрғақ)" : " (қалыпты)") : ""}`);
  if (d.tc != null && d.tc > -100) L.push(`🌡 Ауа температурасы: ${d.tc}°C${d.airCam ? " (термометрден камера оқыды)" : ""}`);
  if (d.ha != null && d.ha >= 0) L.push(`💨 Ауа ылғалдылығы: ${d.ha}%`);
  if (d.lx != null && d.lx >= 0) L.push(`${d.nt ? "🌙" : "☀️"} Жарық: ${d.lx}% (${d.nt ? "түн" : "күн"})`);
  if (d.aw != null) L.push(`🚿 Автосуару: ${d.aw ? (d.nt && d.nw ? "қосулы, түнде демалып тұр" : "қосулы") : "өшірулі"}`);
  if (!L.length) L.push("Датчик мәліметі әлі жоқ");
  return L;
}
function statusText(last) {
  if (!last) return "⚠️ Фермадан әлі мәлімет келген жоқ.";
  const d = last.d || {};
  if (!online(last)) return `${OFFLINE}\n\nСоңғы мәлімет (${ago(Date.now() - last.ts)}):\n${sensorLines(d).join("\n")}`;
  const extra = [];
  if (!d.ard) extra.push("🤖 Робот (Arduino) ноутбукке қосылмаған");
  else if (d.busy) extra.push(`🤖 Робот қазір жұмыс істеп тұр`);
  if (!d.cam) extra.push("📷 Камера қосылмаған");
  const t = d.today;
  const today = t ? [`📈 Бүгін: ${t.water} рет суарылды${t.ml ? ` (шамамен ${t.ml} мл)` : ""}, ${t.red + t.green} қызанақ сұрыпталды (қызыл ${t.red}, жасыл ${t.green})`] : [];
  return ["📊 Ақылды мини-ферма", ...sensorLines(d), ...today, ...extra].join("\n");
}

// ───────────────────────── ИИ ─────────────────────────
const SYSTEM = [
  "Сен «Ақылды мини-ферма» жобасының ИИ-агрономысың.",
  "Фермада қызанақ өсіп тұрған құмыра, топырақ ылғалдылығы датчигі, бөшкеден су беретін сорғы, ауаның температурасы мен ылғалдылығын өлшейтін DHT11, жарық датчигі, камера және піскен қызанақты сұрыптайтын робот-қол бар.",
  "Әрқашан тек қазақ тілінде, қарапайым күнделікті сөздермен жаз. 2-4 қысқа сөйлем. Бірінші сөйлем - басты қорытынды, мысалы: «Топырақ құрғақ, жапырақтары сарғая бастады, суару керек.»",
  "Нормалар: топырақ ылғалдылығы құрғақ шегінен жоғары және 85%-дан төмен, ауа 18-28°C, ауа ылғалдылығы 35-70%.",
  "Топырақ құрғақ болса - суару керек деп айт. Топырақ тым дымқыл болса - суармай тұру керек деп айт.",
  "Түнде автосуару өшірулі, бұл қалыпты.",
  "Бағдарламаның пиксель талдауы (жасыл, сары, қоңыр үлесі) берілсе, оны ескер, бірақ суретке де қара. Сурет қараңғы не анық емес болса, соны бір сөзбен айт.",
  "Мәлімет жоқ көрсеткіш туралы айтпа. Ойдан шығарма. Markdown, жұлдызша, тізім белгілерін қолданба.",
].join(" ");
const clean = (t) => String(t).replace(/\*\*/g, "").replace(/^#+\s*/gm, "").replace(/\s—\s/g, " - ").trim();

async function gemini(env, text, b64) {
  const parts = [{ text }];
  if (b64) parts.push({ inline_data: { mime_type: "image/jpeg", data: b64 } });
  const r = await fetch(`https://generativelanguage.googleapis.com/v1beta/models/${env.GEMINI_MODEL || GEMINI_MODEL}:generateContent`, {
    method: "POST",
    headers: { "content-type": "application/json", "x-goog-api-key": env.GEMINI_KEY },
    body: JSON.stringify({ system_instruction: { parts: [{ text: SYSTEM }] }, contents: [{ role: "user", parts }], generationConfig: { temperature: 0.4, maxOutputTokens: 1024 } }),
  });
  if (!r.ok) throw new Error(`Gemini ${r.status}: ${(await r.text()).slice(0, 120)}`);
  const j = await r.json();
  const out = (j.candidates?.[0]?.content?.parts || []).filter((p) => p.text && !p.thought).map((p) => p.text).join("");
  if (!out.trim()) throw new Error("Gemini: бос жауап");
  return clean(out);
}
function cfText(res) {
  const out = typeof res?.response === "string" ? res.response : JSON.stringify(res?.response ?? "");
  if (!out.trim()) throw new Error("Workers AI: бос жауап");
  return clean(out);
}
async function workersAi(env, text, b64) {
  const sys = { role: "system", content: SYSTEM };
  if (!b64) return cfText(await env.AI.run(CF_MODEL, { messages: [sys, { role: "user", content: text }], max_tokens: 400, temperature: 0.4 }));
  const uri = `data:image/jpeg;base64,${b64}`;
  try {
    return cfText(await env.AI.run(CF_MODEL, { messages: [sys, { role: "user", content: [{ type: "text", text }, { type: "image_url", image_url: { url: uri } }] }], max_tokens: 400, temperature: 0.4 }));
  } catch (e) { console.log("scout failed", e.message); }
  const run32 = () => env.AI.run(CF_VISION_BACKUP, { messages: [sys, { role: "user", content: text }], image: uri, max_tokens: 400 });
  try { return cfText(await run32()); } catch (e) {
    if (!/agree|licen/i.test(e.message)) throw e;
    await env.AI.run(CF_VISION_BACKUP, { prompt: "agree" }).catch(() => {});
    return cfText(await run32());
  }
}
const withTimeout = (p, ms, n) => Promise.race([p, new Promise((_, rej) => setTimeout(() => rej(new Error(`${n}: ${ms / 1000} с ішінде жауап жоқ`)), ms))]);
async function ai(env, text, b64 = null) {
  const errs = [];
  if (env.GEMINI_KEY) { try { return await withTimeout(gemini(env, text, b64), 14000, "Gemini"); } catch (e) { errs.push(e.message); } }
  try { return await withTimeout(workersAi(env, text, b64), 28000, "Workers AI"); } catch (e) { errs.push(e.message); }
  throw new Error(errs.join(" | "));
}
// ───────── чтение комнатного термометра-гигрометра с фото (вместо DHT11) ─────────
const METER_SYS = "You read numbers from photos of digital thermometer-hygrometer displays. Answer with JSON only, no other text.";
const METER_ASK = [
  "This photo shows a plant and, somewhere in the frame, a small digital thermometer-hygrometer with an LCD or LED display.",
  "Read the room temperature in degrees Celsius and the relative humidity in percent from that display.",
  "If the display shows an indoor (IN) and outdoor (OUT) value, use the indoor one. If you cannot see the display or the digits clearly, use null.",
  'Answer exactly like: {"t": 23.5, "h": 41} or {"t": null, "h": null}',
].join(" ");
function parseMeter(txt) {
  const m = String(txt).match(/\{[^{}]*\}/);
  if (!m) return { t: null, h: null };
  let o;
  try { o = JSON.parse(m[0]); } catch (e) { return { t: null, h: null }; }
  const num = (v) => (v === null || v === undefined || v === "" || isNaN(+v) ? null : +v);
  let t = num(o.t ?? o.temperature), h = num(o.h ?? o.humidity);
  if (t !== null && (t < -5 || t > 50)) t = null;
  if (h !== null && (h < 5 || h > 99)) h = null;
  return { t: t === null ? null : Math.round(t * 10) / 10, h: h === null ? null : Math.round(h) };
}
async function readMeter(env, b64) {
  const errs = [];
  if (env.GEMINI_KEY) {
    try {
      const r = await withTimeout(fetch(`https://generativelanguage.googleapis.com/v1beta/models/${env.GEMINI_MODEL || GEMINI_MODEL}:generateContent`, {
        method: "POST", headers: { "content-type": "application/json", "x-goog-api-key": env.GEMINI_KEY },
        body: JSON.stringify({ system_instruction: { parts: [{ text: METER_SYS }] }, contents: [{ role: "user", parts: [{ text: METER_ASK }, { inline_data: { mime_type: "image/jpeg", data: b64 } }] }], generationConfig: { temperature: 0, maxOutputTokens: 200 } }),
      }), 14000, "Gemini");
      if (r.ok) {
        const j = await r.json();
        return { ...parseMeter((j.candidates?.[0]?.content?.parts || []).filter((p) => p.text && !p.thought).map((p) => p.text).join("")), by: "gemini" };
      }
      errs.push("Gemini " + r.status);
    } catch (e) { errs.push(e.message); }
  }
  try {
    const res = await withTimeout(env.AI.run(CF_MODEL, { messages: [{ role: "system", content: METER_SYS }, { role: "user", content: [{ type: "text", text: METER_ASK }, { type: "image_url", image_url: { url: `data:image/jpeg;base64,${b64}` } }] }], max_tokens: 60, temperature: 0 }), 16000, "Workers AI");
    const out = typeof res?.response === "string" ? res.response : JSON.stringify(res?.response ?? "");
    return { ...parseMeter(out), by: "workers-ai" };
  } catch (e) { errs.push(e.message); }
  return { t: null, h: null, err: errs.join(" | ") };
}

// ───────── распознавание фруктов и овощей в кадре ─────────
const FRUIT_SYS = "You identify fruits, vegetables and berries in photos. Answer with JSON only, no other text.";
const FRUIT_ASK = [
  "List every fruit, vegetable and berry you can clearly see in this photo, real or plastic toy ones.",
  "Ignore leaves, whole plants, people, hands and other objects.",
  "For each kind give: name (lowercase English, singular, e.g. tomato, cucumber, apple), count, and ripe (true, false, or null if unclear).",
  "Green tomatoes are not ripe. If two tomatoes differ in ripeness, list them as separate items.",
  "If you are not sure what it is, do not list it. If there are none, return an empty list.",
  'Answer exactly like: {"items":[{"name":"tomato","count":2,"ripe":true}]} or {"items":[]}',
].join(" ");
const FRUIT_KK = {
  tomato: "қызанақ", "cherry tomato": "шие қызанақ", cucumber: "қияр", apple: "алма", pear: "алмұрт", banana: "банан",
  orange: "апельсин", tangerine: "мандарин", mandarin: "мандарин", lemon: "лимон", lime: "лайм", grapefruit: "грейпфрут",
  grape: "жүзім", strawberry: "құлпынай", raspberry: "таңқурай", blueberry: "көкжидек", cherry: "шие", plum: "алхоры",
  apricot: "өрік", peach: "шабдалы", watermelon: "қарбыз", melon: "қауын", kiwi: "киви", pineapple: "ананас",
  mango: "манго", pomegranate: "анар", persimmon: "хурма", fig: "інжір", avocado: "авокадо", coconut: "кокос",
  carrot: "сәбіз", potato: "картоп", onion: "пияз", garlic: "сарымсақ", cabbage: "қырыққабат", cauliflower: "гүлді қырыққабат",
  broccoli: "брокколи", pepper: "бұрыш", "bell pepper": "тәтті бұрыш", "chili pepper": "ащы бұрыш", eggplant: "баялды",
  zucchini: "кәді", pumpkin: "асқабақ", squash: "асқабақ", beet: "қызылша", beetroot: "қызылша", radish: "шомыр",
  turnip: "шалғам", corn: "жүгері", pea: "бұршақ", bean: "үрмебұршақ", lettuce: "салат жапырағы", mushroom: "саңырауқұлақ",
};
function fruitKey(n) {
  n = n.replace(/[^a-z ]/g, "").trim();
  return [n, n.replace(/es$/, ""), n.replace(/s$/, "")].find((k) => FRUIT_KK[k]) || null;
}
function parseFruits(txt) {
  txt = String(txt);
  let list = null;
  const m = txt.match(/\{[\s\S]*\}/);
  if (m) { try { list = JSON.parse(m[0]).items; } catch (e) {} }
  if (!Array.isArray(list)) {
    // ответ обрезан на середине: берём целые объекты, какие успели прийти
    list = (txt.match(/\{[^{}]*"name"[^{}]*\}/g) || []).map((s) => { try { return JSON.parse(s); } catch (e) { return null; } }).filter(Boolean);
    if (!list.length && !/"items"\s*:\s*\[\s*\]/.test(txt)) return null;
  }
  return list
    .map((x) => ({ name: String(x.name || "").toLowerCase(), count: Math.max(1, Math.round(+x.count) || 1), ripe: typeof x.ripe === "boolean" ? x.ripe : null }))
    .map((x) => ({ ...x, name: fruitKey(x.name) }))
    .filter((x) => x.name)
    .map((x) => ({ ...x, kk: FRUIT_KK[x.name] }))
    .slice(0, 8);
}
async function recognize(env, b64) {
  const res = await env.AI.run(CF_MODEL, { messages: [{ role: "system", content: FRUIT_SYS }, { role: "user", content: [{ type: "text", text: FRUIT_ASK }, { type: "image_url", image_url: { url: `data:image/jpeg;base64,${b64}` } }] }], max_tokens: 350, temperature: 0 });
  const out = typeof res?.response === "string" ? res.response : JSON.stringify(res?.response ?? "");
  const items = parseFruits(out);
  if (!items) throw new Error("fruits: " + out.slice(0, 100));
  return items;
}
const RIPE_KINDS = ["tomato", "strawberry", "banana", "apple", "pear", "peach", "apricot", "plum", "cherry", "mango", "persimmon", "raspberry", "grape", "melon", "watermelon", "orange", "tangerine", "mandarin", "lemon"];
function fruitLine(items) {
  if (!items.length) return "🍎 ИИ кадрдан жеміс не көкөніс тапқан жоқ.";
  const ripe = (x) => (x.ripe === null || !RIPE_KINDS.includes(x.name) ? "" : x.ripe ? " (піскен)" : " (піспеген)");
  const s = items.map((x) => `${x.kk} ${x.count} дана${ripe(x)}`);
  return `🍎 ИИ таныды: ${s.join(", ")}.`;
}

function analyzePrompt(d, off, hasImg) {
  const L = hasImg
    ? ["Суретте қызанақ өсімдігі көрінсе, оны бағала: жапырақтың түсі (сау жасыл, сарғайған, қураған), солуы, дақтары. Өсімдік көрінбесе, жапырақ туралы айтпа.", "Жемістер мен көкөністерді санама, оларды бағдарлама бөлек анықтайды.", "Датчиктерді қосып, қысқа қорытынды жаз.", "", "Датчиктер:", ...sensorLines(d)]
    : ["Сурет жоқ (камера қосылмаған), жапырақ туралы ештеңе айтпа.", "Тек датчиктер бойынша қысқа қорытынды жаз.", "", "Датчиктер:", ...sensorLines(d)];
  if (d && d.dry) L.push(`Құрғақ шегі: ${d.dry}%`);
  if (off && off.stats && off.stats.plant > 0) {
    const s = off.stats;
    L.push("", `Бағдарламаның пиксель талдауы: өсімдік кадрдың ${s.plant}%, оның ішінде жасыл ${s.green}%, сары ${s.yellow}%, қоңыр ${s.brown}%.${s.dark ? " Сурет қараңғы." : ""}`);
  }
  return L.join("\n");
}

// ───────────────────────── обработка сообщений бота ─────────────────────────
const HELP = [
  "🌿 Ақылды мини-ферма боты",
  "",
  `${BTN.status} - топырақ, ауа, жарық`,
  `${BTN.photo} - камера суретке түсіреді, ИИ жемістер мен көкөністерді таниды және жапырақты талдайды`,
  `${BTN.water} - топырақ құрғақ болса суарады`,
  `${BTN.check} - ылғалдылықты өлшейді`,
  `${BTN.sort} - робот-қол қызанақты түсіне қарай сұрыптайды`,
  `${BTN.auto} - суару мен сұрыптау қатарынан`,
  `${BTN.stop} - роботты бірден тоқтатады`,
  "",
  "Кез келген сұрақ жазуға болады, ИИ ферманың көрсеткіштеріне қарап жауап береді.",
  "Күн сайын таңертең 9:00-де ферманың суреті мен қорытындысы келеді.",
].join("\n");

async function handleUpdate(env, u) {
  const m = u.message;
  if (!m || !m.chat) return;
  const chat = m.chat.id, h = hub(env);
  const text = (m.text || "").trim();
  const st = await h.getState();
  const paired = st.chats.includes(chat);

  if (!paired) {
    if (/^\d{4}$/.test(text)) {
      if (await h.pair(chat, text)) return say(env, chat, `✅ Ферма қосылды!\n\n${HELP}`);
      return tg(env, "sendMessage", { chat_id: chat, text: "❌ PIN-код қате. Бағдарламадағы «ИИ-талдау» бөлімінде тұрған 4 цифрды жіберіңіз." });
    }
    return tg(env, "sendMessage", { chat_id: chat, text: "Сәлеметсіз бе! 👋\nФерманы басқару үшін ноутбуктағы «Ақылды ферма» бағдарламасының «ИИ-талдау» бөлімінде тұрған 4 цифрлы PIN-кодты жіберіңіз.", reply_markup: { remove_keyboard: true } });
  }

  if (text.startsWith("/start") || text === BTN.help || text.startsWith("/help")) {
    return say(env, chat, HELP);
  }
  if (text.startsWith("/unpair")) { await h.unpair(chat); return tg(env, "sendMessage", { chat_id: chat, text: "Бұл чат фермадан ажыратылды.", reply_markup: { remove_keyboard: true } }); }
  if (text === BTN.status || text.startsWith("/status")) return say(env, chat, statusText(st.last));

  const isCmd = text === BTN.photo || text.startsWith("/photo") || text === BTN.stop || text.startsWith("/stop") || RUN[text] || RUN[text.split(/[@\s]/)[0]];
  if (isCmd && !online(st.last)) return say(env, chat, statusText(st.last));
  if (text === BTN.photo || text.startsWith("/photo")) {
    await h.push("snap", chat);
    return say(env, chat, "📷 Камера суретке түсіріп, ИИ талдап жатыр… (10-20 секунд)");
  }
  if (text === BTN.stop || text.startsWith("/stop")) {
    await h.push("!", chat);
    return say(env, chat, "⛔ Тоқтату командасы жіберілді.");
  }
  const n = RUN[text] || RUN[text.split(/[@\s]/)[0]];
  if (n) {
    const d = st.last.d || {};
    if (!d.ard) return say(env, chat, "🤖 Робот (Arduino) ноутбукке қосылмаған.");
    if (d.busy) return say(env, chat, "🤖 Робот қазір басқа жұмыс істеп тұр. Біраздан соң қайталаңыз немесе «Тоқта» басыңыз.");
    await h.push(`run ${n}`, chat);
    return say(env, chat, `${RUN_TXT[n]}: команда жіберілді, ферма орындап жатыр…`);
  }
  if (text) {
    await tg(env, "sendChatAction", { chat_id: chat, action: "typing" });
    const ctxText = online(st.last) ? `Ферманың қазіргі көрсеткіштері:\n${sensorLines(st.last.d).join("\n")}` : "Ферма қазір желіде емес.";
    try { return say(env, chat, `🤖 ${await ai(env, `${ctxText}\n\nСұрақ: ${text}`)}`); }
    catch (e) { return say(env, chat, "⚠️ ИИ қазір жауап бере алмады, біраздан соң қайталап көріңіз."); }
  }
}

// ───────────────────────── маршруты ─────────────────────────
const J = (o, status = 200) => new Response(JSON.stringify(o), { status, headers: { "content-type": "application/json; charset=utf-8" } });

export default {
  async fetch(req, env, ctx) {
    const url = new URL(req.url);
    const dev = () => env.DEVICE_KEY && req.headers.get("x-key") === env.DEVICE_KEY;

    // синхронизация с ноутбуком: показания -> команды
    if (req.method === "POST" && url.pathname === "/api/sync") {
      if (!dev()) return J({ err: "key" }, 403);
      const body = await req.json().catch(() => ({}));
      const h = hub(env);
      if (body.newPin) await h.newPin();
      const r = await h.sync(body.d || {});
      if (!r.bot && env.TG_TOKEN) {
        ctx.waitUntil((async () => { const me = await tg(env, "getMe", {}); if (me.ok) await h.setBot(me.result.username); })());
      }
      return J({ ...r, tg: !!env.TG_TOKEN, ai: true });
    }

    // ИИ-талдау: {d, off:{stats,text}, img: base64, tg: [chat]|"all"|null, title}
    if (req.method === "POST" && url.pathname === "/api/analyze") {
      if (!dev()) return J({ err: "key" }, 403);
      const b = await req.json().catch(() => ({}));
      let text, isAi = true, note = "";
      const fr = b.img ? withTimeout(recognize(env, b.img), 32000, "fruits").catch((e) => { console.log(e.message); return null; }) : null;
      try { text = await ai(env, analyzePrompt(b.d, b.off, !!b.img), b.img || null); }
      catch (e) {
        isAi = false;
        text = (b.off && b.off.text) || "Талдау жасалмады.";
        note = "ИИ қазір жауап бермеді, бағдарламаның өз талдауы көрсетілді.";
      }
      const fruits = fr ? await fr : null;
      if (fruits) text = `${fruitLine(fruits)}\n${text}`;
      if (b.tg) {
        ctx.waitUntil((async () => {
          const { chats } = await hub(env).getState();
          const targets = b.tg === "all" ? chats : (Array.isArray(b.tg) ? b.tg : [b.tg]).filter((c) => chats.includes(c));
          const cap = [b.title || "🌿 ИИ-көз", "", isAi ? `🤖 ${text}` : `🧮 ${text}`, note ? `\n⚠️ ${note}` : "", "", ...sensorLines(b.d)].join("\n");
          if (b.img) { const bytes = b64ToBytes(b.img); await Promise.all(targets.map((c) => sendPhoto(env, c, bytes, cap))); }
          else await Promise.all(targets.map((c) => say(env, c, cap)));
        })());
      }
      return J({ ok: true, ai: isAi, text, note, fruits });
    }

    // температура и влажность воздуха с фото комнатного термометра: {img: base64}
    if (req.method === "POST" && url.pathname === "/api/meter") {
      if (!dev()) return J({ err: "key" }, 403);
      const b = await req.json().catch(() => ({}));
      if (!b.img) return J({ t: null, h: null, err: "no image" });
      return J(await readMeter(env, b.img));
    }

    // сообщение в бот от фермы (итог команды, автополив)
    if (req.method === "POST" && url.pathname === "/api/event") {
      if (!dev()) return J({ err: "key" }, 403);
      const b = await req.json().catch(() => ({}));
      if (b.text) {
        const { chats } = await hub(env).getState();
        const targets = !b.chat || b.chat === "all" ? chats : chats.filter((c) => c === b.chat);
        ctx.waitUntil(Promise.all(targets.map((c) => say(env, c, b.text))));
      }
      return J({ ok: true });
    }

    if (req.method === "POST" && url.pathname === "/tg") {
      const secret = (await sha256hex(`tg:${env.DEVICE_KEY}`)).slice(0, 48);
      if (req.headers.get("x-telegram-bot-api-secret-token") !== secret) return new Response("no", { status: 403 });
      const u = await req.json();
      ctx.waitUntil(handleUpdate(env, u).catch((e) => console.log("update error", e)));
      return new Response("ok");
    }

    // настройка вебхука: /setup?key=ADMIN_KEY
    if (url.pathname === "/setup") {
      if (url.searchParams.get("key") !== env.ADMIN_KEY) return new Response("bad key", { status: 403 });
      if (!env.TG_TOKEN) return new Response("TG_TOKEN не задан", { status: 400 });
      const secret = (await sha256hex(`tg:${env.DEVICE_KEY}`)).slice(0, 48);
      const hook = await tg(env, "setWebhook", { url: `${url.origin}/tg`, secret_token: secret, allowed_updates: ["message"], drop_pending_updates: true });
      await tg(env, "setMyCommands", { commands: [
        { command: "status", description: "Көрсеткіштер" }, { command: "photo", description: "Сурет + ИИ" },
        { command: "water", description: "Суару" }, { command: "check", description: "Тексеру" },
        { command: "sort", description: "Сұрыптау" }, { command: "auto", description: "Авто" },
        { command: "stop", description: "Тоқта" }, { command: "help", description: "Көмек" },
      ] });
      const me = await tg(env, "getMe", {});
      if (me.ok) await hub(env).setBot(me.result.username);
      return new Response(`${hook.ok ? "OK" : "ОШИБКА"}: ${JSON.stringify(hook)}\nБот: @${me.ok ? me.result.username : "?"}`, { headers: { "content-type": "text/plain; charset=utf-8" } });
    }

    if (url.pathname === "/") {
      const { last, chats } = await hub(env).getState();
      return new Response(`Ақылды мини-ферма OK\nферма: ${online(last) ? "в сети" : "не в сети"}\nчатов: ${chats.length}`, { headers: { "content-type": "text/plain; charset=utf-8" } });
    }
    return new Response("not found", { status: 404 });
  },

  // 09:00 по Алматы: утренний отчёт (фото + ИИ)
  async scheduled(ev, env, ctx) {
    const h = hub(env);
    const st = await h.getState();
    if (st.chats.length) {
      if (online(st.last)) await h.push("report", null);
      else await broadcast(env, `🌅 Күнделікті есеп\n\n${statusText(st.last)}`);
    }
  },
};
