// story.js —— 晞亞的劇情模式（海龜湯／情境猜謎）
//
// 一般模式：照常回答問題，偶爾（很少）帶一點跟她過去有關、但不是線索的小細節。
// 劇情模式：葬問是非題，晞亞只回「是／不是／不重要」，猜中就說出真相。
//   主線三章（她的身世），要用好感度（愛心）解鎖；支線五題，隨時可以玩。
//   進度用工牌 ID 記在伺服器（跟好感度同一個地方），重刷韌體不會不見。
// 劇情內容放在 lore.js（編碼過），每次只把正在玩的那一題交給 AI。
//
// 切換：
//   「來玩謎題」「出題」「海龜湯」→ 進入；「結束」「不玩了」→ 離開；「換一題」→ 下一題
//   提到「晞亞」或問她自己的過去 → 先試著進入主線；AI 判斷其實是一般問題就標 [離開] 照常回答，
//   分不出來就標 [確認] 反問「你是在問我的事嗎？」，下一句說「是／對」才進入。
//   工牌設定或網頁的開關（sm=0/1）直接決定模式。
import { Buffer } from "node:buffer";
import { LORE } from "./lore.js";

let lore = null;
export function loreData() {
  if (lore) return lore;
  const key = Buffer.from("xia-811-neon-harbor");
  const b = Buffer.from(LORE, "base64");
  for (let i = 0; i < b.length; i++) b[i] = b[i] ^ key[i % key.length] ^ (i * 7 & 255);
  lore = JSON.parse(b.toString("utf8"));
  return lore;
}

const allQuests = () => [...loreData().main, ...loreData().side];
const questById = (id) => allQuests().find((q) => q.id === id) || null;

export function stNew() {
  return { mode: 0, q: null, fresh: false, solved: [], clues: {}, ask: null };
}
export function stFix(s) {
  const n = stNew();
  if (!s || typeof s !== "object") return n;
  return {
    mode: s.mode ? 1 : 0,
    q: typeof s.q === "string" && questById(s.q) ? s.q : null,
    fresh: !!s.fresh,
    solved: Array.isArray(s.solved) ? s.solved.filter((x) => questById(x)) : [],
    clues: s.clues && typeof s.clues === "object" ? s.clues : {},
    ask: typeof s.ask === "string" ? s.ask.slice(0, 120) : null,
    miss: Math.max(0, Math.min(99, s.miss | 0)),
    hl: Math.max(0, Math.min(3, s.hl | 0)),   // v38：這一個線索已經給到第幾級提示
  };
}

// 存放：跟好感度一樣（房間就是工牌 ID 時用自己的儲存；否則問工牌 ID 那一個 Durable Object；都沒有才用 KV）
export async function stGet(env, id) {
  try {
    if (env.AFF_LOCAL && env.STORE) return stFix(await env.STORE.get("st"));
    if (env.TALK) {
      const r = await env.TALK.get(env.TALK.idFromName(id)).fetch(new Request("https://room/st"));
      return stFix(r.ok ? await r.json() : null);
    }
    if (env.MEM) return stFix(JSON.parse((await env.MEM.get("st:" + id)) || "null"));
  } catch (e) {
    console.log("story load failed:", String(e.message || e).slice(0, 80));
  }
  return stNew();
}
export async function stPut(env, id, s) {
  try {
    if (env.AFF_LOCAL && env.STORE) return await env.STORE.put("st", s);
    if (env.TALK) return await env.TALK.get(env.TALK.idFromName(id)).fetch(new Request("https://room/st", { method: "PUT", body: JSON.stringify(s) }));
    if (env.MEM) return await env.MEM.put("st:" + id, JSON.stringify(s));
  } catch (e) {
    console.log("story save failed:", String(e.message || e).slice(0, 80));
  }
}

const mainOpen = (q, score) => (score | 0) >= (q.gate | 0);
// 主線現在輪到哪一章（全部解開就是 null）
function mainNext(s) {
  return loreData().main.find((q) => !s.solved.includes(q.id)) || null;
}
// 冒險卡住的那道鎖（v28）：storyRoute 每輪設定，pickQuest 優先出這題
let WANT = null;
// 下一題：冒險現在要的鑰匙謎題優先；再來主線能玩就主線，否則隨機一題還沒解開的支線
function pickQuest(s, score, preferMain = true) {
  const w = WANT && questById(WANT);
  if (w && !s.solved.includes(w.id) && w.id !== s.q && (w.gate === undefined || mainOpen(w, score))) return w.id;
  const m = mainNext(s);
  if (preferMain && m && mainOpen(m, score)) return m.id;
  const side = loreData().side.filter((q) => !s.solved.includes(q.id) && q.id !== s.q);
  if (side.length) return side[Math.floor(Math.random() * side.length)].id;
  if (m && mainOpen(m, score)) return m.id;
  return null;
}

const START_RE = /(來|一起|陪我)?玩(個|一下)?(謎題|猜謎|海龜湯)|出(個|一)?題|海龜湯|猜謎遊戲|劇情模式/;
const END_RE = /(結束|不玩了|不猜了|不要玩了|先不玩|離開(謎題|劇情)|退出|停止遊戲)/;
const NEXT_RE = /(換一題|下一題|換題|換個謎題|別題)/;
const NAME_RE = /(晞亞|希亞|西亞|稀亞|夕亞|熙亞|曦亞)/;
const SELF_RE = /你(的)?(過去|身世|以前|小時候|家人|爸|媽|來歷|秘密|祕密|從哪|到底是|為什麼叫|害怕|怕什麼|在怕|記得|故事|經歷)|811|八一一/;
// 基本資料（名字、生日、身高…）：直接回答，不切劇情模式；除非同時問到她的過去
const PROFILE_RE = /(你是誰|叫什麼|名字|生日|幾歲|年紀|年齡|身高|多高|血型|喜歡|討厭|興趣|嗜好|口頭禪|星座)/;
const PAST_RE = /(過去|身世|以前|小時候|家人|爸|媽|來歷|秘密|祕密|從哪|記得|故事|經歷|為什麼叫)/;
const MAIN_RE = /(主線|你的事|你的過去|你的身世)/;
const YES_RE = /^\s*(是|對|嗯|沒錯|就是|當然|是啊|對啊|嗯嗯|是的)/;

// 每輪回答前：看聽到的話決定這一輪用哪個模式、給 AI 什麼劇情內容。
// 回傳 { prompt, search }，會直接改 s（呼叫的地方負責存）。sm = 工牌／網頁開關送來的 0/1（沒送是 undefined）
export function storyRoute(s, heard, score, sm, want = null) {
  WANT = want;
  const h = String(heard || "");
  let note = "";
  let tentative = false;
  if (sm === 0 || sm === 1) {
    if (sm !== s.mode) { s.mode = sm; if (sm === 1 && !s.q) { s.q = pickQuest(s, score); s.fresh = !!s.q; } }
    s.ask = null;
  }
  if (s.mode === 1) {
    if (END_RE.test(h)) {
      s.mode = 0; s.ask = null;
      note = "葬剛說要結束謎題。用一句話照你的個性收尾，不要再提謎題的內容；如果他同時問了別的問題就照常回答。";
    } else if (NEXT_RE.test(h)) {
      s.q = pickQuest(s, score, false) || s.q; s.fresh = true;
      note = "葬剛說要換一題，已經幫你換好了：這不是一般問題，標籤用 [提示]，直接說出這一題的湯面，不要自己編別的題目。";
    } else if (MAIN_RE.test(h)) {
      const m = mainNext(s);
      if (m && mainOpen(m, score)) { s.q = m.id; s.fresh = true; }
      else if (m) note = "葬想聽你的過去，但下一段你還不想說（好感度不夠）。用一句話嘴硬地拒絕，然後照常回答目前這題。";
    }
  } else if (s.ask && YES_RE.test(h)) {   // 上一句問了「你是在問我的事嗎？」，他說是
    s.mode = 1;
    const m = mainNext(s);
    s.q = m && mainOpen(m, score) ? m.id : pickQuest(s, score);
    s.fresh = true;
    note = `葬剛才問的是「${s.ask}」，他確認是在問你的事。`;
    if (m && !mainOpen(m, score)) note += "但你的過去下一段你還不想說（好感度不夠）：用一句話嘴硬地帶過，改出這一題。";
    s.ask = null;
  } else if (s.q && NEXT_RE.test(h)) {   // 剛剛離開了謎題，又說「換一題」：回到謎題，換下一題
    s.mode = 1; s.ask = null;
    s.q = pickQuest(s, score, false) || s.q; s.fresh = true;
    note = "葬剛說要換一題，已經幫你換好了：這不是一般問題，標籤用 [提示]，直接說出這一題的湯面，不要自己編別的題目。";
  } else if (START_RE.test(h)) {
    s.mode = 1; s.ask = null;
    if (!s.q) { s.q = pickQuest(s, score); s.fresh = true; }
  } else if ((NAME_RE.test(h) || SELF_RE.test(h)) && !(PROFILE_RE.test(h) && !PAST_RE.test(h))) {   // 可能在問她的事：先試著進主線，AI 可以改判
    s.ask = null;
    tentative = true;
    const m = mainNext(s);
    s.mode = 1;
    if (m && mainOpen(m, score)) { if (s.q !== m.id) { s.q = m.id; s.fresh = true; } }
    else if (!s.q) { s.q = pickQuest(s, score); s.fresh = !!s.q; }
    if (m && !mainOpen(m, score)) note = "葬可能想知道你的過去，但下一段你還不想說（好感度不夠）。如果他真的在問你的過去，用一句話嘴硬地帶過，改出目前這題。";
  } else {
    s.ask = null;
  }
  if (s.mode === 1 && !s.q) { s.q = pickQuest(s, score); s.fresh = !!s.q; }   // 上一題剛解開：換下一題
  if (s.fresh) { s.miss = 0; s.hl = 0; }   // 新的一題：重新算沒問到線索的次數
  if (s.mode !== 1) return { story: false, prompt: normalPrompt() + (note ? "\n" + note : ""), search: true };
  if (!s.q) {
    s.mode = 0;
    if (tentative) return { story: false, prompt: normalPrompt(), search: true };
    return { story: false, prompt: normalPrompt() + "\n葬想玩謎題，但所有謎題都已經解開了（或還沒解鎖）。用一句話告訴他，照你的個性。", search: true };
  }
  return { story: true, tentative, prompt: storyPrompt(s, tentative, note), search: tentative };
}

function normalPrompt() {
  const L = loreData();
  return `【你的過去】${L.city}\n你偶爾（大約每十次回答才一次）可以順口帶一個關於自己的小細節，只能從這些裡面挑、只說半句、不要解釋：${L.hints.join("；")}。` +
    "絕對不要主動講你的身世或過去發生的事；被追問就嘴硬帶過。";
}

// v38 卡關提示：連續 5 題沒有新線索就給一次，一次比一次明白（方向 → 關鍵字 → 接近答案），都對準同一個還沒找到的線索
const HINT_EVERY = 5;
const HINT_LV = ["",
  "第一級「方向」：只說可以往哪一類的事去問（人物、時間、地點、原因…），不要說出線索裡的字",
  "第二級「關鍵字」：給他一個跟這個線索有關的關鍵字，叫他拿去問，不要說這個字代表什麼",
  "第三級「接近答案」：把這個線索講到只差一步，留最後一點讓他自己問出來"];
const hintDue = (s, tentative) => !tentative && !s.fresh && (s.miss | 0) >= HINT_EVERY - 1;
function hintTarget(s, q) {
  const have = new Set(s.clues[q.id] || []);
  const i = q.clues.findIndex((_, k) => !have.has(k));
  return i < 0 ? "湯底最核心的那件事" : `第 ${i + 1} 個線索`;
}
function storyPrompt(s, tentative, note) {
  const q = questById(s.q);
  const got = (s.clues[q.id] || []).map((i) => i + 1);
  const isMain = q.id.startsWith("m");
  let p = `【劇情模式：海龜湯】你在跟葬玩情境猜謎。${loreData().city}\n` +
    `這一題是${isMain ? "你自己的過去（主線）" : "霓港的一個都市傳說（支線）"}「${q.title}」。\n` +
    `湯面（可以說）：${q.face}\n` +
    `湯底（秘密，只有你知道，絕對不能直接說出來、也不能暗示答案）：${q.truth}\n` +
    `關鍵線索（秘密）：${q.clues.map((c, i) => `${i + 1}. ${c}`).join(" ")}\n` +
    (got.length ? `葬已經問出來的線索：${got.join("、")}。\n` : "") +
    "規則：葬會問是非題或直接猜答案。是非題用「是」「不是」「不重要」回答，一定要講白話，讓他聽得懂你在回答哪一件事，不准用比喻、繞口令或打啞謎。\n" +
    "他問到的事是對的，但不是關鍵線索：答 [是]，用一句白話確認他問的那件事（例如他問「是實驗嗎」，就說「對，跟實驗有關。」），不要多給資訊。\n" +
    "他猜的人、事、原因跟湯底不一樣（例如猜錯了是誰），要答 [不是]；[不重要] 只用在跟湯底完全沒關係的細節。\n" +
    "回答的最前面一定要加一個標籤（不會被念出來）：[是]、[不是] 或 [不重要]。如果他這一問剛好問出某個關鍵線索，就把線索編號加在標籤裡，例如 [是#2]，" +
    `然後用一句白話把那個線索的意思說清楚（可以說線索本身，但不能說出湯底），再說他現在找到幾個線索（${q.clues.length} 個裡面的第幾個）。\n` +
    "只有他把湯底最核心的那件事大致講出來，才算 [猜中]，然後用兩三句把真相講完整；他只是猜對某個線索、或問到一半，一律當普通是非題回答，寧可答 [不是] 也不要亂判 [猜中]。\n" +
    "每個是非答案都要跟湯底一致，也要跟你前面講過的答案一致，不可以前後矛盾。\n" +
    "如果他說的不是是非題（例如「為什麼」「然後呢」「接下來」這種開放式問題），不用凶他改問法：標籤用 [提示]，照你的個性給一句自然的回應，順手指一個可以往哪裡問的方向（不能說出湯底）。\n" +
    "如果他要你重講題目、或卡住要提示，標籤用 [提示]，用白話重講一次湯面，再給一個具體的方向：告訴他可以往哪一類的事去問（例如「你可以問問看那個人當時在哪裡」），不能直接說出線索。\n" +
    "如果他說的話跟這個謎題完全無關，是在問現實世界現在的事（例如今天的天氣、時事、知識、要你幫忙查東西），標籤用 [離開]，然後照平常的方式正常回答他的問題；你們還在玩謎題，回答完可以用半句話把他拉回來。\n" +
    "問你的基本資料（名字、生日、年紀、身高、血型、喜歡和討厭的東西、興趣）不算謎題：標籤用 [離開]，照平常的方式回答。\n" +
    "只有葬說「結束」才會結束謎題，你自己不能結束。\n" +
    "注意：問題裡出現天氣、時間、地點、家人等字眼，如果問的是謎題故事裡發生的事（例如「那天」「當時」「停電的時候」「你小時候」「你爸爸／媽媽」），那就是在問謎題，一律照是非題回答；跟湯底沒關係就標 [不重要]，不要標 [離開]。\n";
  if (s.fresh) p += "這是這一題的開頭，不管他這句說了什麼（就算他在問線索或猜答案），你這一回合【唯一的任務】就是把完整湯面丟給他：標籤一定用 [提示]，用白話把那件怪事完整講出來，最後一句清楚說要他猜什麼，再提醒他用是非題問你。這一回合不要判斷是非、不要確認線索、不要判猜中，等他聽完題目下一句再開始。\n";
  else if (hintDue(s, tentative)) p += `葬卡關了，已經連續 ${s.miss} 題沒問到新的線索。先照規則回答這一問，標籤照這一問的答案放；如果這一問還是沒問出新線索，後面再主動給一句提示，對準${hintTarget(s, q)}。${HINT_LV[Math.min(3, (s.hl | 0) + 1)]}。不能說出湯底。\n`;
  else if (s.hl && !tentative) p += `如果他要提示，就再講一次${hintTarget(s, q)}的提示，${HINT_LV[s.hl]}。不能說出湯底。\n`;
  if (tentative) {
    p += "注意：葬剛剛提到你或你的事，但不一定是想玩謎題。如果他明顯在問一般的事（例如只是叫你的名字再問天氣、時事、要你幫忙），標籤用 [離開] 照常回答；" +
      "如果他問的是你的家人、你的過去，或這一題故事裡的人和事，就不是一般問題，照上面的規則回答；" +
      "如果他確實在問你的過去，就照上面的規則（題目還沒說過就先說湯面）；如果你真的分不出來，標籤用 [確認]，整個回答只說「你是在問我的事嗎？」。\n";
  }
  if (note) p += note + "\n";
  p += "主線全部解開之前，不准用其他方式透露你的身世。";
  return p;
}

// 劇情模式的標籤：[是] [不是#2] [不重要] [猜中] [提示] [離開] [確認]
const STORY_TAG_RE = /^\s*[\[［](是|不是|不重要|猜中|提示|離開|確認)(?:\s*[#＃]\s*([\d,，、 #＃]+))?[\]］]\s*/;
export function parseStoryTag(sentence) {
  const m = STORY_TAG_RE.exec(sentence);
  if (!m) return null;
  const nums = (m[2] || "").split(/[,，、 #＃]+/).map((x) => parseInt(x, 10)).filter((x) => x > 0);
  return { verdict: m[1], clues: nums, rest: sentence.slice(m[0].length) };
}
export const STORY_TAG_STRIP = /[\[［](是|不是|不重要|猜中|提示|離開|確認)([#＃][\d,，、 #＃]*)?[\]］]/g;

// 回答的第一句解析出標籤之後：更新進度。回傳表情代碼
// v23：已經在玩謎題時，[離開] 只代表這一句是一般問題，照常回答但不離開；只有「結束」或設定開關才會離開。
// 只有剛剛因為提到晞亞而「試著」進來的那一輪（tentative），[離開]／[確認] 才會回到一般模式。
export function storyApply(s, tag, heard, tentative = false) {
  if (!tag || s.mode !== 1) return null;
  const q = questById(s.q);
  if (tag.verdict === "離開") { if (tentative) s.mode = 0; return null; }
  if (tag.verdict === "確認") { if (tentative) { s.mode = 0; s.ask = String(heard || "").slice(0, 120); } return "think"; }
  const due = hintDue(s, tentative);   // 這一輪的提示詞有沒有叫她給提示（要在改 fresh 之前看）
  s.fresh = false;
  let hit = false;
  if (q && tag.clues.length) {
    const have = new Set(s.clues[q.id] || []);
    const n0 = have.size;
    for (const n of tag.clues) if (n >= 1 && n <= q.clues.length) have.add(n - 1);
    s.clues[q.id] = [...have].sort((a, b) => a - b);
    hit = have.size > n0;
  }
  // 連續沒問到新線索的次數：滿 5 題給一次提示、重新算，下次提示升一級；找到新線索就從第一級重來。
  // 重講題目、要提示（[提示]）不算一題，也不歸零
  if (hit || tag.verdict === "猜中") { s.miss = 0; s.hl = 0; }
  else if (tag.verdict === "是" || tag.verdict === "不是" || tag.verdict === "不重要") {
    if (due) { s.miss = 0; s.hl = Math.min(3, (s.hl | 0) + 1); }
    else s.miss = (s.miss | 0) + 1;
  }
  if (tag.verdict === "猜中" && q) {
    if (!s.solved.includes(q.id)) s.solved.push(q.id);
    s.clues[q.id] = q.clues.map((_, i) => i);
    s.q = null;
    return "surprised";
  }
  if (tag.verdict === "是") return "happy";
  if (tag.verdict === "不是") return "think";
  return "normal";
}

// 進度頁：沒解開的題目只顯示 ？？？
export function storyProgress(s, score) {
  const L = loreData();
  const row = (q, i, kind) => {
    const solved = s.solved.includes(q.id);
    return {
      kind, n: i + 1, solved,
      title: solved ? q.title : null,
      active: s.mode === 1 && s.q === q.id,
      clues: (s.clues[q.id] || []).length, total: q.clues.length,
      locked: kind === "main" && !solved && !mainOpen(q, score),
      gate: kind === "main" ? Math.ceil((q.gate | 0) / 10) : 0,
    };
  };
  return { main: L.main.map((q, i) => row(q, i, "main")), side: L.side.map((q, i) => row(q, i, "side")) };
}
