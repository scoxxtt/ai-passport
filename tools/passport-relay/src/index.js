// passport-relay —— AI 工牌的 Gemini 中繼站（Cloudflare Worker）
//
// 流程：工牌 POST 錄音(PCM) → Groq Whisper 轉文字（很快）
//       → 同時問 Gemini 和 Groq：Gemini 在 GEMINI_WAIT_MS 內回就用 Gemini，否則用 Groq
//       → Gemini TTS 念出來（太慢就只回文字）→ 把「文字 + 語音」一起回傳給工牌
//       沒設 GROQ_API_KEY 時退回舊流程：Gemini 直接聽錄音回答。
//
// 需要在 Cloudflare 設定的密鑰（Settings → Variables and Secrets，類型選 Secret）：
//   GEMINI_API_KEY  你在 Google AI Studio 申請的金鑰
// 一般變數（Settings → Variables and Secrets，類型選 Text）：
//   DEVICE_IDS      允許使用的工牌 ID（工牌螢幕上會顯示），多台用逗號分隔
//                   沒列在這裡的裝置一律拒絕，防止別人盜用你的 Gemini 額度
// 可選（不填就用預設值）：
//   CHAT_MODEL      預設 gemini-flash-lite-latest（最快的 Flash-Lite，不做深度思考）
//   TTS_MODEL       預設 gemini-3.1-flash-tts-preview
//   TTS_VOICE       預設 Kore
//   GROQ_API_KEY    （Secret）console.groq.com 的免費金鑰
//   GROQ_STT_MODEL  預設 whisper-large-v3-turbo
//   GROQ_MODEL      預設 openai/gpt-oss-120b
//   GEMINI_WAIT_MS  預設 4500：等 Gemini 回答的時間，超過就改用 Groq
//   GAS_URL         Google Apps Script 網址（tools/passport-relay/gas-proxy.gs）。
//   GAS_SECRET      （Secret）與 Apps Script 程式第 1 行相同的密碼。
//                   設定 GAS_URL 後，呼叫 Gemini 會改走 Google 自家主機，避開
//                   Cloudflare 從香港出口時 Gemini 回「User location is not supported」。
//
// 回傳給工牌的二進位格式（小端序）：
//   "PPT1"                 4 bytes 識別碼
//   text_len  uint32       回答文字的 UTF-8 長度
//   text      bytes        回答文字
//   rate      uint32       語音取樣率（0 = 沒有語音，只顯示文字）
//   pcm       bytes...     16-bit 單聲道 PCM，一直到結尾

import { Buffer } from "node:buffer"; // 原生 base64，比手寫迴圈快很多（免費方案每次只有 10ms CPU）

const MAX_UPLOAD = 16000 * 2 * 15; // 最多 15 秒 16kHz 16-bit 錄音

const SYSTEM_PROMPT = `你是掛在使用者胸前的 AI 工牌助理，使用者在台灣。
一律用台灣慣用的繁體中文口語回答，語氣自然。
回答會顯示在很小的螢幕上並念出來，所以要非常精簡：最多 3 句、80 個字以內，不要用 Markdown、條列或表情符號。
如果聽不清楚，就簡短請對方再說一次。`;

export default {
  async fetch(request, env) {
    const url = new URL(request.url);

    if (request.method === "GET" && url.pathname === "/") {
      return new Response("passport-relay OK v3\n", { headers: { "content-type": "text/plain; charset=utf-8" } });
    }
    if (request.method !== "POST" || url.pathname !== "/chat") {
      return new Response("Not found\n", { status: 404 });
    }
    const id = (request.headers.get("x-device-id") || "").toLowerCase();
    const allowed = (env.DEVICE_IDS || "").toLowerCase().split(",").map((x) => x.trim()).filter(Boolean);
    if (!id || !allowed.includes(id)) {
      return reply(env, `這台工牌還沒授權。請把 ID ${id || "?"} 加到 Cloudflare 的 DEVICE_IDS。`, null);
    }
    if (!env.GEMINI_API_KEY) {
      return new Response("GEMINI_API_KEY not set\n", { status: 500 });
    }

    const rate = parseInt(request.headers.get("x-sample-rate") || "16000", 10);
    const pcm = new Uint8Array(await request.arrayBuffer());
    if (pcm.length < rate * 2 * 0.3) return reply(env, "太短了，按住 OK 久一點再說。", null);
    if (pcm.length > MAX_UPLOAD) return reply(env, "錄太長了，請在 15 秒內說完。", null);

    const t0 = Date.now();
    let text;
    try {
      text = env.GROQ_API_KEY ? await answerFast(env, wav(pcm, rate)) : await askGemini(env, wav(pcm, rate));
    } catch (e) {
      console.log("answer failed", Date.now() - t0, "ms:", String(e.message || e));
      return reply(env, "AI 沒有回應：" + shortErr(e), null);
    }
    const t1 = Date.now();
    console.log("answer ok", t1 - t0, "ms, audio bytes", pcm.length);

    let audio = null;
    try {
      audio = await speak(env, text);
      console.log("tts ok", Date.now() - t1, "ms");
    } catch (e) {
      // TTS 太慢、額度用完或失敗時，只回文字
      console.log("tts failed", Date.now() - t1, "ms:", String(e.message || e));
    }
    return reply(env, text, audio);
  },
};

async function askGemini(env, wavBytes) {
  const model = env.CHAT_MODEL || "gemini-flash-lite-latest";
  const body = {
    systemInstruction: { parts: [{ text: SYSTEM_PROMPT }] },
    contents: [{
      role: "user",
      parts: [
        { inlineData: { mimeType: "audio/wav", data: b64(wavBytes) } },
        { text: "請回答錄音裡的問題或回應錄音裡說的話。" },
      ],
    }],
    generationConfig: { maxOutputTokens: 300, temperature: 0.7 },
  };
  const data = await retry(() => gemini(env, model, body, 7000));
  const parts = data?.candidates?.[0]?.content?.parts || [];
  const text = parts.map((p) => p.text || "").join("").trim();
  if (!text) throw new Error("empty answer");
  return text;
}

async function speak(env, text) {
  const model = env.TTS_MODEL || "gemini-3.1-flash-tts-preview";
  const body = {
    contents: [{ parts: [{ text }] }],
    generationConfig: {
      responseModalities: ["AUDIO"],
      speechConfig: { voiceConfig: { prebuiltVoiceConfig: { voiceName: env.TTS_VOICE || "Kore" } } },
    },
  };
  const data = await gemini(env, model, body, 7000);
  const inline = data?.candidates?.[0]?.content?.parts?.find((p) => p.inlineData)?.inlineData;
  if (!inline?.data) throw new Error("no audio");
  const m = /rate=(\d+)/.exec(inline.mimeType || "");
  const srcRate = m ? parseInt(m[1], 10) : 24000;
  // 工牌固定用 16kHz 播放，避免音訊晶片切換取樣率
  return { rate: 16000, pcm: resample(unb64(inline.data), srcRate, 16000) };
}

async function geminiDirect(env, model, body, timeoutMs) {
  const res = await fetch(
    `https://generativelanguage.googleapis.com/v1beta/models/${model}:generateContent`,
    {
      method: "POST",
      headers: { "content-type": "application/json", "x-goog-api-key": env.GEMINI_API_KEY },
      body: JSON.stringify(body),
      signal: AbortSignal.timeout(timeoutMs),
    },
  );
  if (!res.ok) throw new Error(`${res.status} ${(await res.text()).slice(0, 200)}`);
  return res.json();
}

function reply(env, text, audio) {
  const t = new TextEncoder().encode(text);
  const pcm = audio ? audio.pcm : new Uint8Array(0);
  const out = new Uint8Array(12 + t.length + pcm.length);
  const v = new DataView(out.buffer);
  out.set([0x50, 0x50, 0x54, 0x31], 0); // "PPT1"
  v.setUint32(4, t.length, true);
  out.set(t, 8);
  v.setUint32(8 + t.length, audio ? audio.rate : 0, true);
  out.set(pcm, 12 + t.length);
  return new Response(out, { headers: { "content-type": "application/octet-stream" } });
}

function resample(bytes, from, to) {
  if (from === to) return bytes;
  const src = new Int16Array(bytes.buffer, bytes.byteOffset, bytes.length >> 1);
  const n = Math.floor((src.length * to) / from);
  const dst = new Int16Array(n);
  const step = from / to;
  for (let i = 0; i < n; i++) {
    const x = i * step, j = x | 0, f = x - j;
    const a = src[j], b = j + 1 < src.length ? src[j + 1] : a;
    dst[i] = a + (b - a) * f;
  }
  return new Uint8Array(dst.buffer);
}

function wav(pcm, rate) {
  const h = new DataView(new ArrayBuffer(44));
  const s = (o, str) => [...str].forEach((c, i) => h.setUint8(o + i, c.charCodeAt(0)));
  s(0, "RIFF"); h.setUint32(4, 36 + pcm.length, true); s(8, "WAVE");
  s(12, "fmt "); h.setUint32(16, 16, true); h.setUint16(20, 1, true); h.setUint16(22, 1, true);
  h.setUint32(24, rate, true); h.setUint32(28, rate * 2, true); h.setUint16(32, 2, true); h.setUint16(34, 16, true);
  s(36, "data"); h.setUint32(40, pcm.length, true);
  const out = new Uint8Array(44 + pcm.length);
  out.set(new Uint8Array(h.buffer), 0);
  out.set(pcm, 44);
  return out;
}

function b64(bytes) {
  return Buffer.from(bytes.buffer, bytes.byteOffset, bytes.length).toString("base64");
}

function unb64(str) {
  return new Uint8Array(Buffer.from(str, "base64"));
}

function shortErr(e) {
  const m = String(e.message || e);
  if (m.startsWith("429")) return "免費額度暫時用完，等一下再試。";
  if (m.startsWith("400") || m.startsWith("403") || m.startsWith("404")) return "金鑰或模型設定有問題。";
  if (/timeout|abort/i.test(m)) return "等太久了，請再試一次。";
  return m.slice(0, 40);
}

async function gemini(env, model, body, timeoutMs) {
  if (!env.GAS_URL) return geminiDirect(env, model, body, timeoutMs);
  const res = await fetch(env.GAS_URL, {
    method: "POST",
    headers: { "content-type": "application/json" },
    body: JSON.stringify({ secret: env.GAS_SECRET, key: env.GEMINI_API_KEY, model, body }),
    redirect: "follow",
    signal: AbortSignal.timeout(timeoutMs + 8000),
  });
  if (!res.ok) throw new Error(`${res.status} proxy`);
  const j = await res.json();
  if (j.status !== 200) throw new Error(`${j.status} ${String(j.body).slice(0, 200)}`);
  return JSON.parse(j.body);
}

// Gemini 免費版偶爾會卡住不回應：逾時或 5xx 就重試，最多 3 次
async function retry(fn) {
  for (let i = 0; ; i++) {
    try {
      return await fn();
    } catch (e) {
      const m = String(e.message || e);
      if (i >= 2 || !/^5\d\d|timeout|abort/i.test(m)) throw e;
      console.log("retry", i + 1, m.slice(0, 80));
    }
  }
}

// ---- 快速路線：Groq 轉文字 → Gemini / Groq 搶答 ----

async function answerFast(env, wavBytes) {
  const t0 = Date.now();
  const heard = await groqTranscribe(env, wavBytes);
  console.log("stt ok", Date.now() - t0, "ms:", heard.slice(0, 60));
  if (!heard) return "沒聽清楚，可以再說一次嗎？";

  const groq = groqChat(env, heard).then((t) => ({ who: "groq", t }), (e) => ({ who: "groq", e }));
  const gem = geminiText(env, heard).then((t) => ({ who: "gemini", t }), (e) => ({ who: "gemini", e }));
  const wait = parseInt(env.GEMINI_WAIT_MS || "4500", 10);
  const first = await Promise.race([gem, sleep(wait).then(() => null)]);
  if (first && first.t) return first.t;
  if (first && first.e) console.log("gemini failed:", String(first.e.message || first.e).slice(0, 120));
  else console.log("gemini slow, using groq");
  const g = await groq;
  if (g.t) return g.t;
  // Groq 也失敗：再給 Gemini 一點時間
  console.log("groq failed:", String(g.e.message || g.e).slice(0, 120));
  const late = await gem;
  if (late.t) return late.t;
  throw late.e || g.e;
}

async function groqTranscribe(env, wavBytes) {
  const fd = new FormData();
  fd.append("file", new Blob([wavBytes], { type: "audio/wav" }), "audio.wav");
  fd.append("model", env.GROQ_STT_MODEL || "whisper-large-v3-turbo");
  fd.append("language", "zh");
  fd.append("prompt", "以下是台灣人用繁體中文說的話。");
  fd.append("response_format", "json");
  const res = await fetch("https://api.groq.com/openai/v1/audio/transcriptions", {
    method: "POST",
    headers: { authorization: `Bearer ${env.GROQ_API_KEY}` },
    body: fd,
    signal: AbortSignal.timeout(8000),
  });
  if (!res.ok) throw new Error(`${res.status} stt ${(await res.text()).slice(0, 160)}`);
  const j = await res.json();
  return String(j.text || "").trim();
}

async function groqChat(env, heard) {
  const model = env.GROQ_MODEL || "openai/gpt-oss-120b";
  const body = {
    model,
    messages: [
      { role: "system", content: SYSTEM_PROMPT },
      { role: "user", content: heard },
    ],
    max_completion_tokens: 600,
    temperature: 0.7,
  };
  if (model.startsWith("openai/gpt-oss")) body.reasoning_effort = "low";
  const res = await fetch("https://api.groq.com/openai/v1/chat/completions", {
    method: "POST",
    headers: { "content-type": "application/json", authorization: `Bearer ${env.GROQ_API_KEY}` },
    body: JSON.stringify(body),
    signal: AbortSignal.timeout(12000),
  });
  if (!res.ok) throw new Error(`${res.status} chat ${(await res.text()).slice(0, 160)}`);
  const j = await res.json();
  const t = String(j?.choices?.[0]?.message?.content || "").trim();
  if (!t) throw new Error("empty groq answer");
  return t;
}

async function geminiText(env, heard) {
  const model = env.CHAT_MODEL || "gemini-flash-lite-latest";
  const body = {
    systemInstruction: { parts: [{ text: SYSTEM_PROMPT }] },
    contents: [{ role: "user", parts: [{ text: heard }] }],
    generationConfig: { maxOutputTokens: 300, temperature: 0.7 },
  };
  const data = await gemini(env, model, body, 7000);
  const parts = data?.candidates?.[0]?.content?.parts || [];
  const t = parts.map((p) => p.text || "").join("").trim();
  if (!t) throw new Error("empty gemini answer");
  return t;
}

function sleep(ms) {
  return new Promise((r) => setTimeout(r, ms));
}
